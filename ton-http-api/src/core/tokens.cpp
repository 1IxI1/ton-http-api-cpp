#include "tokens.h"

#include <sstream>
#include <tuple>

#include "block/block-auto.h"
#include "td/utils/logging.h"
#include "td/utils/misc.h"
#include "userver/engine/mutex.hpp"
#include "utils/common.hpp"
#include "vm/boc.h"
#include "vm/cells/CellBuilder.h"

namespace ton_http::core::tokens {
namespace {
namespace api = ton::tonlib_api;

// Keep cleanup errors visible on normal completion, and release the handle on exceptional exits too.
template <typename Run, typename Cleanup>
auto WithCleanup(const Run& run, const Cleanup& cleanup) -> decltype(run()) {
  auto result = [&] {
    try {
      return run();
    } catch (...) {
      if (auto status = cleanup(); status.is_error()) {
        LOG(DEBUG) << "Token contract cleanup failed: " << status;
      }
      throw;
    }
  }();
  TRY_STATUS(cleanup());
  return result;
}

td::Result<Stack> GetStack(const Query& query, const std::string& method, size_t minimum, StackBuilder args = {}) {
  TRY_RESULT(result, query(method, std::move(args)));
  if (result->exit_code_ != 0) {
    return td::Status::Error(500, PSLICE() << method << " exit code " << result->exit_code_ << " != 0");
  }
  if (result->stack_.size() < minimum) {
    return td::Status::Error(500, PSLICE() << method << " stack size " << result->stack_.size() << " < " << minimum);
  }
  return std::move(result->stack_);
}

td::Status ReadContent(const std::string& bytes, bool& onchain, std::map<std::string, std::string>& values) {
  TRY_RESULT(cell, vm::std_boc_deserialize(bytes, true, true));
  TRY_RESULT_PREFIX(content, utils::parse_token_data(std::move(cell)), "Failed to parse token content: ");
  std::tie(onchain, values) = std::move(content);
  return td::Status::OK();
}

api::object_ptr<api::tvm_StackEntry> Number(const std::string& value) {
  return api::make_object<api::tvm_stackEntryNumber>(api::make_object<api::tvm_numberDecimal>(value));
}

struct Reader {
  const std::string& address;
  const Query& query;
  bool skip_verification;
  const Load& load;
  ParentContracts& parents;
  const std::optional<Snapshot>& snapshot;

  td::Result<TokenDataResultPtr> checkJettonMaster() const;
  td::Result<TokenDataResultPtr> checkJettonWallet() const;
  td::Result<TokenDataResultPtr> checkNFTCollection() const;
  td::Result<TokenDataResultPtr> checkNFTItem() const;
};

td::Result<TokenDataResultPtr> Reader::checkJettonMaster() const {
  TRY_RESULT(stack, GetStack(query, "get_jetton_data", 5));
  auto data = std::make_unique<JettonMasterDataResult>(address);
  TRY_RESULT_ASSIGN(data->total_supply_, utils::number_from_tvm_stack_entry(stack[0]));
  TRY_RESULT_ASSIGN(data->mintable_, utils::boolean_from_tvm_stack_entry(stack[1]));
  TRY_RESULT_ASSIGN(data->admin_address_, utils::address_from_tvm_stack_entry(stack[2]));
  TRY_RESULT(bytes, utils::cell_bytes_from_tvm_stack_entry(stack[3]));
  TRY_STATUS(ReadContent(bytes, data->jetton_content_onchain_, data->jetton_content_));
  TRY_RESULT_ASSIGN(data->jetton_wallet_code_, utils::cell_bytes_from_tvm_stack_entry(stack[4]));
  return std::move(data);
}

td::Result<TokenDataResultPtr> Reader::checkJettonWallet() const {
  TRY_RESULT(stack, GetStack(query, "get_wallet_data", 4));
  TRY_RESULT(result_mintless, query("is_claimed", {}));
  auto data = std::make_unique<JettonWalletDataResult>(address);
  TRY_RESULT_ASSIGN(data->balance_, utils::number_from_tvm_stack_entry(stack[0]));
  TRY_RESULT_ASSIGN(data->owner_address_, utils::address_from_tvm_stack_entry(stack[1]));
  TRY_RESULT_ASSIGN(data->jetton_master_address_, utils::address_from_tvm_stack_entry(stack[2]));

  // mintless
  if (result_mintless->exit_code_ == 0 && result_mintless->stack_.size() == 1) {
    if (auto r_is_claimed = utils::boolean_from_tvm_stack_entry(result_mintless->stack_[0]); r_is_claimed.is_ok()) {
      data->mintless_is_claimed_ = r_is_claimed.move_as_ok();
    }
  }

  TRY_RESULT_ASSIGN(data->jetton_wallet_code_, utils::cell_bytes_from_tvm_stack_entry(stack[3]));

  if (skip_verification) {
    return std::move(data);
  }

  // construct owner_address cell
  TRY_RESULT(owner_address_std, block::StdAddress::parse(data->owner_address_));

  vm::CellBuilder anycast_cb;
  anycast_cb.store_bool_bool(false);
  auto anycast_cell = anycast_cb.finalize();
  td::Ref<vm::CellSlice> anycast_cs = vm::load_cell_slice_ref(anycast_cell);

  vm::CellBuilder cb;
  block::gen::t_MsgAddressInt.pack_addr_std(cb, anycast_cs, owner_address_std.workchain, owner_address_std.addr);
  TRY_RESULT(owner_address_cell, vm::std_boc_serialize(cb.finalize()));

  TRY_STATUS(parents.verify(snapshot, data->jetton_master_address_, load, [&](const Query& master) -> td::Status {
    TRY_RESULT(reply, GetStack(master, "get_wallet_address", 1, [bytes = owner_address_cell.as_slice().str()] {
      Stack args;
      args.push_back(api::make_object<api::tvm_stackEntrySlice>(api::make_object<api::tvm_slice>(bytes)));
      return args;
    }));
    TRY_RESULT(wallet_address_from_master, utils::address_from_tvm_stack_entry(reply[0]));
    TRY_RESULT(address_std, block::StdAddress::parse(address));
    TRY_RESULT(address_from_master_std, block::StdAddress::parse(wallet_address_from_master));
    address_std.bounceable = address_from_master_std.bounceable = true;
    address_std.testnet = address_from_master_std.testnet = false;
    if (address_from_master_std != address_std) {
      return td::Status::Error(409, "Verification on master failed");
    }
    return td::Status::OK();
  }));
  data->is_validated_ = true;
  return std::move(data);
}

td::Result<TokenDataResultPtr> Reader::checkNFTCollection() const {
  TRY_RESULT(stack, GetStack(query, "get_collection_data", 3));
  auto data = std::make_unique<NFTCollectionDataResult>(address);
  TRY_RESULT_ASSIGN(data->next_item_index_, utils::number_from_tvm_stack_entry(stack[0]));
  TRY_RESULT(bytes, utils::cell_bytes_from_tvm_stack_entry(stack[1]));
  TRY_STATUS(ReadContent(bytes, data->collection_content_onchain_, data->collection_content_));
  TRY_RESULT_ASSIGN(data->owner_address_, utils::address_from_tvm_stack_entry(stack[2]));
  return std::move(data);
}

td::Result<TokenDataResultPtr> Reader::checkNFTItem() const {
  TRY_RESULT(stack, GetStack(query, "get_nft_data", 3));
  auto data = std::make_unique<NFTItemDataResult>(address);
  TRY_RESULT_ASSIGN(data->init_, utils::boolean_from_tvm_stack_entry(stack[0]));
  TRY_RESULT_ASSIGN(data->index_, utils::number_from_tvm_stack_entry(stack[1]));
  TRY_RESULT_ASSIGN(data->collection_address_, utils::address_from_tvm_stack_entry(stack[2]));

  // TEP-62 leaves the last two fields undefined until initialization.
  std::string individual_content;
  if (data->init_) {
    if (stack.size() < 5) {
      return td::Status::Error(500, "Initialized NFT is missing owner or content");
    }
    TRY_RESULT_ASSIGN(data->owner_address_, utils::address_from_tvm_stack_entry(stack[3]));
    TRY_RESULT_ASSIGN(individual_content, utils::cell_bytes_from_tvm_stack_entry(stack[4]));
    if (data->collection_address_.empty()) {
      TRY_STATUS(ReadContent(individual_content, data->content_onchain_, data->content_));
    }
  }

  if (skip_verification || data->collection_address_.empty()) {
    data->is_validated_ = !skip_verification;
    return std::move(data);
  }

  std::string full_content;
  TRY_STATUS(parents.verify(snapshot, data->collection_address_, load, [&](const Query& collection) -> td::Status {
    TRY_RESULT(reply, GetStack(collection, "get_nft_address_by_index", 1, [index = data->index_] {
      Stack args;
      args.push_back(Number(index));
      return args;
    }));
    TRY_RESULT(address_from_collection, utils::address_from_tvm_stack_entry(reply[0]));
    TRY_RESULT(address_std, block::StdAddress::parse(address));
    TRY_RESULT(address_from_collection_std, block::StdAddress::parse(address_from_collection));
    if (address_from_collection_std != address_std) {
      return td::Status::Error(409, "Verification on collection failed");
    }
    if (data->init_) {
      auto make_args = [index = data->index_, bytes = std::move(individual_content)] {
        Stack args;
        args.push_back(Number(index));
        args.push_back(api::make_object<api::tvm_stackEntryCell>(api::make_object<api::tvm_cell>(bytes)));
        return args;
      };
      TRY_RESULT(content, GetStack(collection, "get_nft_content", 1, std::move(make_args)));
      TRY_RESULT_ASSIGN(full_content, utils::cell_bytes_from_tvm_stack_entry(content[0]));
    }
    return td::Status::OK();
  }));
  data->is_validated_ = true;
  if (!data->init_) {
    return std::move(data);
  }
  TRY_STATUS(ReadContent(full_content, data->content_onchain_, data->content_));

  // dns resolve
  TRY_RESULT(result_dns, query("dnsresolve", [] {
    Stack args;
    auto zero_byte_cell = vm::CellBuilder().store_bytes("\0").finalize();
    auto boc = vm::std_boc_serialize(zero_byte_cell).move_as_ok();
    args.push_back(api::make_object<api::tvm_stackEntrySlice>(api::make_object<api::tvm_slice>(boc.as_slice().str())));
    args.push_back(Number("0"));
    return args;
  }));
  if (result_dns->exit_code_ == 0 && result_dns->stack_.size() == 2) {
    TRY_RESULT(result_domain, query("get_domain", {}));
    if (result_domain->exit_code_ == 0) {
      if (result_domain->stack_.empty()) {
        LOG(DEBUG) << "get_domain returned an empty stack";
      } else if (auto r_domain_cell_str = utils::cell_bytes_from_tvm_stack_entry(result_domain->stack_[0]);
                 r_domain_cell_str.is_error()) {
        LOG(DEBUG) << "Invalid get_domain result: " << r_domain_cell_str.error();
      } else {
        auto r_domain_cell = vm::std_boc_deserialize(r_domain_cell_str.move_as_ok(), true, true);
        if (r_domain_cell.is_ok()) {
          auto domain_cell = r_domain_cell.move_as_ok();
          auto domain_cs = vm::load_cell_slice_ref(domain_cell);
          auto r_domain = td::hex_decode(domain_cs->as_bitslice().to_hex());
          if (r_domain.is_ok()) {
            auto domain = r_domain.move_as_ok();
            data->domain_ = domain + ".ton";

            std::stringstream ss;
            domain_cs->print_rec(ss, 0);
            LOG(DEBUG) << "domain cs: " << ss.str() << " domain: " << domain;
          }
        } else {
          LOG(DEBUG) << "Failed to parse domain cell: " << r_domain_cell.error();
        }
      }
    } else {
      LOG(DEBUG) << "Failed to get domain with exit_code: " << result_domain->exit_code_;
    }
    LOG(INFO) << "parsing dns content";
    if (auto r_dns_content_data = utils::cell_bytes_from_tvm_stack_entry(result_dns->stack_[1]);
        r_dns_content_data.is_error()) {
      LOG(DEBUG) << "Invalid dnsresolve content: " << r_dns_content_data.error();
    } else {
      if (auto r_dns_content_cell = vm::std_boc_deserialize(r_dns_content_data.move_as_ok(), true, true);
          r_dns_content_cell.is_error()) {
        LOG(ERROR) << r_dns_content_cell.move_as_error_prefix("Failed to unpack dns content cell: ");
      } else {
        auto dns_content_cell = r_dns_content_cell.move_as_ok();
        if (auto r_dns_content = utils::parse_dns_content(std::move(dns_content_cell)); r_dns_content.is_error()) {
          LOG(ERROR) << r_dns_content.move_as_error_prefix("Failed to parse dns content from the cell: ");
        } else {
          data->dns_content_ = r_dns_content.move_as_ok();
          data->is_dns_ = true;
        }
      }
    }
  }
  return std::move(data);
}
}  // namespace

struct ParentContracts::Group {
  userver::engine::Mutex use;
  std::optional<td::Result<Contract>> loaded;
  size_t readers{0};
};

td::Status ParentContracts::verify(
  const std::optional<Snapshot>& snapshot,
  const std::string& address,
  const Load& load,
  const std::function<td::Status(const Query&)>& check
) {
  if (!snapshot) {
    TRY_RESULT(parent, load(address));
    return WithCleanup([&] { return check(parent.run); }, parent.forget);
  }

  const auto key = std::make_pair(*snapshot, address);
  std::shared_ptr<Group> group;
  {
    std::lock_guard lock(mutex_);
    auto& current = groups_[key];
    if (!current) {
      current = std::make_shared<Group>();
    }
    group = current;
    ++group->readers;
  }
  auto verify_one = [&]() -> td::Status {
    // TONlib supports successive getters on one handle. Keep them serial, as for a single NFT.
    std::lock_guard lock(group->use);
    if (!group->loaded) {
      group->loaded.emplace(load(address));
    }
    if (group->loaded->is_error()) {
      return group->loaded->error().clone();
    }
    return check(group->loaded->ok().run);
  };
  auto release = [&]() -> td::Status {
    {
      std::lock_guard lock(mutex_);
      // Stop admitting readers as soon as the first check finishes. A busy collection cannot
      // keep a handle alive indefinitely. Existing readers, including waiters, still own it.
      if (auto it = groups_.find(key); it != groups_.end() && it->second == group) {
        groups_.erase(it);
      }
      if (--group->readers != 0) {
        return td::Status::OK();
      }
    }
    return group->loaded && group->loaded->is_ok() ? group->loaded->ok().forget() : td::Status::OK();
  };
  return WithCleanup(verify_one, release);
}

td::Result<TokenDataResultPtr> get_token_data(
  const std::string& address,
  bool skip_verification,
  const Load& load,
  ParentContracts& parents,
  const std::optional<Snapshot>& snapshot
) {
  TRY_RESULT(contract, load(address));
  const Reader reader{address, contract.run, skip_verification, load, parents, snapshot};
  auto detect = [&]() -> td::Result<TokenDataResultPtr> {
    // A contract may expose several interfaces. A match includes parsing and parent verification.
    using Check = td::Result<TokenDataResultPtr> (Reader::*)() const;
    static constexpr std::pair<const char*, Check> checks[] = {
      {"Jetton master", &Reader::checkJettonMaster},
      {"Jetton wallet", &Reader::checkJettonWallet},
      {"NFT collection", &Reader::checkNFTCollection},
      {"NFT item", &Reader::checkNFTItem},
    };
    for (const auto& [name, check] : checks) {
      auto result = (reader.*check)();
      if (result.is_error()) {
        LOG(DEBUG) << name << ": " << result.error();
      } else if (auto data = result.move_as_ok()) {
        return std::move(data);
      }
    }
    return td::Status::Error(409, PSLICE() << "Smart contract " << address << " is not Jetton or NFT");
  };
  return WithCleanup(detect, contract.forget);
}
}  // namespace ton_http::core::tokens
