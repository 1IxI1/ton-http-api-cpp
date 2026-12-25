#include "core/tokens.h"

#include "block/block-parse.h"
#include "td/utils/tests.h"
#include "userver/engine/async.hpp"
#include "userver/engine/future.hpp"
#include "userver/engine/run_standalone.hpp"
#include "userver/formats/json.hpp"
#include "userver/formats/serialize/variant.hpp"
#include "userver/logging/log.hpp"
#include "vm/boc.h"
#include "vm/cells/CellBuilder.h"

#include "converters/accounts.hpp"
#include "utils/common.hpp"

namespace {
namespace api = ton::tonlib_api;
namespace converters = ton_http::converters;
namespace engine = userver::engine;
namespace json = userver::formats::json;
namespace tokens = ton_http::core::tokens;
using Wallet = ton_http::schemas::v2::WalletInformation;
using Result = api::smc_runGetMethod::ReturnType;

std::string Boc(td::Ref<vm::Cell> cell) {
  return vm::std_boc_serialize(cell).move_as_ok().as_slice().str();
}

TEST(Accounts, WalletDispatchAndUnsignedFields) {
  auto state = api::make_object<api::raw_fullAccountState>();
  state->balance_ = 100;
  state->last_transaction_id_ = api::make_object<api::internal_transactionId>(17, std::string(32, 'x'));
  state->code_ = Boc(vm::CellBuilder().finalize());
  state->data_ = "invalid";
  auto unknown = converters::Convert<Wallet>(state);
  int reads = 0;
  auto load = [&] {
    ++reads;
    return vm::std_boc_deserialize(state->data_);
  };
  converters::DecodeWalletData(unknown, "unsupported", load);
  ASSERT_EQ(reads, 0);
  ASSERT_TRUE(!unknown.wallet && !unknown.wallet_type && !unknown.seqno);
  const auto common = json::ValueBuilder{unknown}.ExtractValue();
  ASSERT_EQ(common["balance"].As<std::string>(), "100");
  ASSERT_EQ(common["account_state"].As<std::string>(), "active");
  ASSERT_EQ(common["last_transaction_id"]["lt"].As<std::string>(), "17");

  const std::string v4 = "/rX/aCDi/w2Ug+fg1iyBfYRniftK5YDIeIZtlZ2r1cA=";
  const std::string v5 = "IINLe3KxEhR+Gy+0V7hOdNGjDwT3N9T2KmaOlVLSty8=";
  const std::string tg = "4wkRQgvvEZHAnc5Yud8rTKTC2cODzDtqkRcDSf+nDiw=";
  for (const auto& hash : {v4, v5, tg}) {
    for (std::int64_t n : {0x7ffffffeLL, 0x7fffffffLL, 0x80000000LL, 0x80000001LL, 0xffffffffLL}) {
      vm::CellBuilder cb;
      if (hash == v5) {
        cb.store_long(1, 1);
      } else if (hash == tg) {
        cb.store_long(7, 8);
      }
      state->data_ = Boc(cb.store_long(n, 32).store_long(0xffffffffLL - n, 32).finalize());
      auto wallet = unknown;
      reads = 0;
      converters::DecodeWalletData(wallet, hash, load);
      ASSERT_EQ(reads, 1);
      ASSERT_TRUE(wallet.wallet);
      auto value = json::ValueBuilder{wallet}.ExtractValue();
      ASSERT_EQ(value["seqno"].As<std::int64_t>(), n);
      ASSERT_EQ(value["wallet_id"].As<std::int64_t>(), 0xffffffffLL - n);
      ASSERT_EQ(value.HasMember("is_signature_allowed"), hash == v5);
      ASSERT_TRUE(value["last_transaction_id"] == common["last_transaction_id"]);
    }
  }
  auto v1 = unknown;
  state->data_ = Boc(vm::CellBuilder().store_long(0xffffffffLL, 32).finalize());
  converters::DecodeWalletData(v1, "oM/CxIruFqJx8s/AtzgtgXVs7LEBfQd/qqs7tgL2how=", load);
  ASSERT_TRUE(v1.wallet && !v1.wallet_id && v1.seqno == 4294967295LL);
  auto short_data = unknown;
  state->data_ = Boc(vm::CellBuilder().store_long(0, 32).finalize());
  converters::DecodeWalletData(short_data, v4, load);
  ASSERT_TRUE(!short_data.wallet && !short_data.wallet_type && !short_data.seqno);
}

block::StdAddress Address(unsigned char value) {
  td::Bits256 hash;
  hash.as_slice().fill(value);
  return block::StdAddress(0, hash.cbits(), true, false);
}

auto AddressEntry(unsigned char value) {
  vm::CellBuilder cb;
  auto address = Address(value);
  CHECK(block::tlb::t_MsgAddressInt.store_std_address(cb, address.workchain, address.addr));
  return api::make_object<api::tvm_stackEntrySlice>(api::make_object<api::tvm_slice>(Boc(cb.finalize())));
}

auto Number(int n) {
  return api::make_object<api::tvm_stackEntryNumber>(api::make_object<api::tvm_numberDecimal>(std::to_string(n)));
}

auto Content() {
  auto bytes = Boc(vm::CellBuilder().store_long(1, 8).store_bytes("ipfs://item").finalize());
  return api::make_object<api::tvm_stackEntryCell>(api::make_object<api::tvm_cell>(bytes));
}

template <typename... Entries>
Result Reply(Entries... entries) {
  tokens::Stack stack;
  (stack.push_back(std::move(entries)), ...);
  return api::make_object<api::smc_runResult>(0, std::move(stack), 0);
}

struct FakeTonlib {
  tokens::ParentContracts parents;
  std::map<std::string, std::function<Result(const std::string&, const tokens::Stack&)>> methods;
  std::vector<std::string> calls;
  std::map<std::string, int> loads;
  std::map<std::string, int> forgets;

  auto read(unsigned char id, std::optional<tokens::Snapshot> snapshot = {}, bool skip_verification = false) {
    auto load = [this](const std::string& address) -> td::Result<tokens::Contract> {
      ++loads[address];
      return tokens::Contract{
        [this, address](const std::string& method, tokens::StackBuilder args) -> td::Result<Result> {
          calls.push_back(method);
          if (auto it = methods.find(method); it != methods.end()) {
            return it->second(address, args ? args() : tokens::Stack{});
          }
          return api::make_object<api::smc_runResult>(0, tokens::Stack{}, 11);
        },
        [this, address] {
          ++forgets[address];
          return td::Status::OK();
        },
      };
    };
    return tokens::get_token_data(Address(id).rserialize(true), skip_verification, load, parents, snapshot);
  }
};

json::Value Json(ton_http::core::TokenDataResultPtr data) {
  return json::ValueBuilder{converters::Convert(data)}.ExtractValue();
}

TEST(Accounts, FirstVerifiedInterfaceWins) {
  FakeTonlib api;
  api.methods["get_jetton_data"] = [](const auto&, const auto&) {
    return Reply(Number(42), Number(-1), AddressEntry(2), Content(), Content());
  };
  api.methods["get_wallet_data"] = [](const auto&, const auto&) {
    return Reply(Number(17), AddressEntry(2), AddressEntry(3), Content());
  };
  api.methods["get_wallet_address"] = [](const auto& account, const auto& args) {
    ASSERT_EQ(account, Address(3).rserialize(true));
    ASSERT_EQ(ton_http::utils::address_from_tvm_stack_entry(args.at(0)).move_as_ok(), Address(2).rserialize(true));
    return Reply(AddressEntry(1));
  };
  api.methods["get_collection_data"] = [](const auto&, const auto&) {
    return Reply(Number(15), Content(), AddressEntry(2));
  };

  auto master = Json(api.read(1).move_as_ok());
  ASSERT_EQ(master["contract_type"].As<std::string>(), "jetton_master");
  ASSERT_EQ(master["total_supply"].As<std::string>(), "42");
  ASSERT_TRUE(api.calls == std::vector<std::string>{"get_jetton_data"});
  ASSERT_EQ(api.loads[Address(1).rserialize(true)], 1);
  ASSERT_TRUE(api.loads == api.forgets);

  api.methods.erase("get_jetton_data");
  api.calls.clear();
  auto wallet = Json(api.read(1).move_as_ok());
  ASSERT_EQ(wallet["contract_type"].As<std::string>(), "jetton_wallet");
  ASSERT_EQ(wallet["balance"].As<std::string>(), "17");
  const std::vector<std::string> checks{"get_jetton_data", "get_wallet_data", "is_claimed", "get_wallet_address"};
  ASSERT_TRUE(api.calls == checks);
  ASSERT_TRUE(api.loads == api.forgets);

  // A failed parent check must release the master before falling through to the next interface.
  api.calls.clear();
  auto collection = Json(api.read(4).move_as_ok());
  ASSERT_EQ(collection["contract_type"].As<std::string>(), "nft_collection");
  ASSERT_EQ(api.calls.size(), checks.size() + 1);
  ASSERT_EQ(api.calls.back(), "get_collection_data");
  ASSERT_TRUE(api.loads == api.forgets);

  api.calls.clear();
  auto unchecked = Json(api.read(4, std::nullopt, true).move_as_ok());
  ASSERT_EQ(unchecked["contract_type"].As<std::string>(), "jetton_wallet");
  ASSERT_EQ(api.calls.size(), 3u);
  ASSERT_EQ(api.calls.back(), "is_claimed");
  ASSERT_TRUE(api.loads == api.forgets);
}

TEST(Accounts, NftInitializationAndCollectionVerification) {
  FakeTonlib api;
  api.methods["get_nft_address_by_index"] = [](const auto& account, const auto& args) {
    ASSERT_EQ(account, Address(3).rserialize(true));
    ASSERT_EQ(ton_http::utils::number_from_tvm_stack_entry(args.at(0)).move_as_ok(), "7");
    return Reply(AddressEntry(1));
  };
  for (bool placeholders : {false, true}) {
    api.calls.clear();
    api.methods["get_nft_data"] = [placeholders](const auto&, const auto&) {
      auto result = Reply(Number(0), Number(7), AddressEntry(3));
      if (placeholders) {
        result->stack_.resize(5);
      }
      return result;
    };
    auto item = Json(api.read(1).move_as_ok());
    ASSERT_TRUE(!item["init"].As<bool>());
    ASSERT_EQ(item["index"].As<std::string>(), "7");
    ASSERT_EQ(item["collection_address"].As<std::string>(), Address(3).rserialize(true));
    ASSERT_TRUE(!item.HasMember("content") && !item.HasMember("owner_address"));
    const std::vector<std::string> checks{
      "get_jetton_data", "get_wallet_data", "get_collection_data", "get_nft_data", "get_nft_address_by_index"
    };
    ASSERT_TRUE(api.calls == checks);
    auto mismatch = api.read(2);
    ASSERT_TRUE(mismatch.is_error());
    ASSERT_EQ(mismatch.error().code(), 409);
    ASSERT_TRUE(api.loads == api.forgets);
  }
  api.methods["get_nft_data"] = [](const auto&, const auto&) { return Reply(Number(-1), Number(7), AddressEntry(3)); };
  ASSERT_TRUE(api.read(1).is_error());
  api.methods["get_nft_data"] = [](const auto&, const auto&) {
    return Reply(Number(-1), Number(7), AddressEntry(3), AddressEntry(4), Content());
  };
  api.methods["get_nft_content"] = [](const auto&, const auto& args) {
    ASSERT_EQ(args.size(), 2u);
    return Reply(Content());
  };
  auto item = Json(api.read(1).move_as_ok());
  ASSERT_TRUE(item["init"].As<bool>());
  ASSERT_EQ(item["owner_address"].As<std::string>(), Address(4).rserialize(true));
  ASSERT_EQ(item["content"]["data"].As<std::string>(), "ipfs://item");
  ASSERT_TRUE(api.loads == api.forgets);
}

TEST(Accounts, ParentSharingIsScopedToClientAndBlock) {
  // One worker guarantees the second reader runs up to the parent mutex before the first resumes.
  engine::RunStandalone(1, [] {
    const tokens::Snapshot block{0, 10, "root", "file"};
    for (auto second : std::vector<std::optional<tokens::Snapshot>>{
           block, tokens::Snapshot{1, 10, "root", "file"}, tokens::Snapshot{0, 11, "other", "file"},
           tokens::Snapshot{0, 10, "fork", "file"}, std::nullopt}) {
      FakeTonlib api;
      engine::Promise<int> first_check;
      engine::Promise<int> second_item;
      auto ready = first_check.get_future();
      auto resume = second_item.get_future();
      api.methods["get_nft_data"] = [&](const auto& account, const auto&) {
        int index = account == Address(1).rserialize(true) ? 1 : 2;
        if (index == 2) {
          second_item.set_value(1);
        }
        return Reply(Number(0), Number(index), AddressEntry(3));
      };
      int checks = 0;
      api.methods["get_nft_address_by_index"] = [&](const auto&, const auto& args) {
        auto index = ton_http::utils::number_from_tvm_stack_entry(args.at(0)).move_as_ok();
        if (++checks == 1) {
          first_check.set_value(1);
          resume.get();
        }
        return Reply(AddressEntry(index == "1" ? 1 : 2));
      };
      auto first = engine::AsyncNoSpan([&] { return api.read(1, second ? std::optional{block} : std::nullopt); });
      ready.get();
      ASSERT_TRUE(api.read(2, second).is_ok());
      ASSERT_TRUE(first.Get().is_ok());
      ASSERT_EQ(checks, 2);
      const auto collection = Address(3).rserialize(true);
      int expected = second == block ? 1 : 2;
      ASSERT_EQ(api.loads[collection], expected);
      ASSERT_TRUE(api.loads == api.forgets);
      ASSERT_TRUE(api.read(1, block).is_ok());
      ASSERT_EQ(api.loads[collection], expected + 1);
      ASSERT_TRUE(api.loads == api.forgets);
    }
  });
}
}  // namespace

int main() {
  auto& runner = td::TestsRunner::get_default();
  runner.run_all();
  return runner.any_test_failed() ? 1 : 0;
}
