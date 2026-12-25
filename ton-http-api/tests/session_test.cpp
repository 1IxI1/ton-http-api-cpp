#include "core/tonlib_worker.h"

#include <algorithm>
#include <array>
#include <set>
#include "block/block-parse.h"
#include "td/utils/tests.h"
#include "vm/boc.h"
#include "vm/cells/CellBuilder.h"

namespace {
namespace api = ton::tonlib_api;
using multiclient::RequestMode;
using multiclient::RequestParameters;
using multiclient::Session;
using multiclient::WorkerPool;
using ton_http::core::TonlibWorker;
using Reply = api::object_ptr<api::Object>;
using namespace std::chrono_literals;

TEST(Sessions, BindOnFirstDispatch) {
  WorkerPool pool(17);
  size_t actor_calls = 0;
  std::vector<size_t> nodes;
  const auto reply = [&](size_t node, const api::Function& call) -> Reply {
    ASSERT_EQ(call.get_id(), api::blocks_getMasterchainInfo::ID);
    nodes.push_back(node);
    return api::make_object<api::blocks_getMasterchainInfo::ReturnType::element_type>();
  };
  TonlibWorker worker({pool, actor_calls, reply});
  auto session = std::make_shared<Session>();
  const auto start = session->start_time();
  pool.update(0, true, false);
  ASSERT_TRUE(worker.getMasterchainInfo(session).is_ok());
  ASSERT_EQ(actor_calls, 1u);
  ASSERT_EQ(nodes.size(), 1u);
  ASSERT_EQ(session->start_time(), start);
  ASSERT_EQ(session->active_workers().front(), 0u);

  // Changing the eligible set only affects new sessions.
  pool.update(0, false, false);
  pool.update(1, true, true);
  ASSERT_TRUE(worker.getMasterchainInfo(session).is_ok());
  ASSERT_EQ(actor_calls, 2u);
  ASSERT_TRUE((nodes == std::vector<size_t>{0, 0}));
  pool.update(1, false, true);
  auto empty = std::make_shared<Session>();
  auto result = worker.getMasterchainInfo(empty);
  ASSERT_TRUE(result.is_error());
  ASSERT_EQ(result.error().code(), 542);
  ASSERT_EQ(actor_calls, 3u);
  ASSERT_EQ(nodes.size(), 2u);
  ASSERT_TRUE(!empty->is_valid());
}

TEST(Sessions, CancelBeforeSelection) {
  auto caller = std::make_shared<Session>();
  multiclient::RequestFunction<api::blocks_getMasterchainInfo> request{.session = caller};
  {
    multiclient::PendingSelection selection(request);
    // Simulate cancellation before the actor receives the request: no commit.
  }
  WorkerPool pool(17);
  pool.update(1, true, false);
  ASSERT_TRUE(pool.session_for_request(request.parameters, request.session).is_ok());
  ASSERT_TRUE(request.session->is_valid());
  ASSERT_TRUE(!caller->is_valid());
}

TEST(Sessions, ArchivalRetry) {
  for (size_t archives : {0, 1, 2}) {
    WorkerPool pool(17);
    pool.update(0, true, archives != 0);
    pool.update(1, archives == 2, true);
    size_t actor_calls = 0;
    std::vector<size_t> nodes;
    const auto reply = [&](size_t node, const api::Function& call) -> Reply {
      ASSERT_EQ(call.get_id(), api::blocks_lookupBlock::ID);
      nodes.push_back(node);
      if (nodes.size() == 1) {
        return api::make_object<api::error>(503, "first failure");
      }
      return api::make_object<api::ton_blockIdExt>();
    };
    TonlibWorker worker({pool, actor_calls, reply});
    auto session = std::make_shared<Session>();
    auto result = worker.lookupBlock(-1, ton::shardIdAll, 1, {}, {}, session);
    ASSERT_EQ(actor_calls, 2u);
    ASSERT_EQ(session->active_workers().front(), nodes.back());
    if (archives == 0) {
      ASSERT_TRUE(result.is_error());
      ASSERT_EQ(result.error().code(), 503);
      ASSERT_EQ(nodes.size(), 1u);
    } else {
      ASSERT_TRUE(result.is_ok());
      ASSERT_EQ(nodes.size(), 2u);
      ASSERT_EQ(nodes.front() == nodes.back(), archives == 1);
    }
  }
}

TEST(Sessions, HistoryRouting) {
  const std::array<std::optional<bool>, 3> filters{false, true, std::nullopt};
  for (const auto archival : filters) {
    for (bool cursor : {false, true}) {
      for (bool fail_first : {false, true}) {
        WorkerPool pool(17);
        pool.update(0, true, false);
        // Force the unfiltered first request onto the ordinary worker.
        pool.update(1, archival.has_value(), true);
        size_t actor_calls = 0;
        std::vector<size_t> nodes;
        int pages = 0;
        const auto reply = [&](size_t node, const api::Function& call) -> Reply {
          nodes.push_back(node);
          pool.update(1, true, true);
          if (fail_first && nodes.size() == 1) {
            return api::make_object<api::error>(503, "first failure");
          }
          if (call.get_id() == api::raw_getAccountState::ID) {
            ASSERT_TRUE(!cursor);
            auto state = api::make_object<api::raw_fullAccountState>();
            state->last_transaction_id_ = api::make_object<api::internal_transactionId>(100, "hash");
            return state;
          }
          ASSERT_EQ(call.get_id(), api::raw_getTransactionsV2::ID);
          auto page = api::make_object<api::raw_transactions>();
          auto tx = api::make_object<api::raw_transaction>();
          tx->transaction_id_ = api::make_object<api::internal_transactionId>(100 - pages * 50, "hash");
          page->transactions_.push_back(std::move(tx));
          ++pages;
          page->previous_transaction_id_ = api::make_object<api::internal_transactionId>(100 - pages * 50, "hash");
          return page;
        };
        TonlibWorker worker({pool, actor_calls, reply});
        auto session = std::make_shared<Session>();
        auto result = worker.getTransactions(
          "account",
          cursor ? std::optional<std::int64_t>(100) : std::nullopt,
          cursor ? "hash" : "",
          0,
          2,
          1,
          true,
          archival,
          session
        );
        ASSERT_EQ(actor_calls, nodes.size());
        if (fail_first && archival.has_value()) {
          ASSERT_TRUE(result.is_error());
          ASSERT_EQ(result.error().code(), 503);
          ASSERT_EQ(nodes.size(), 1u);
          ASSERT_EQ(nodes.front(), *archival ? 1u : 0u);
          continue;
        }
        ASSERT_TRUE(result.is_ok());
        ASSERT_EQ(pages, 2);
        const size_t last = archival.value_or(fail_first) ? 1 : 0;
        std::vector<size_t> expected(cursor ? 2 : 3, last);
        if (fail_first) {
          expected.insert(expected.begin(), 0);
        }
        ASSERT_TRUE(nodes == expected);
        ASSERT_EQ(session->active_workers().front(), last);
      }
    }
  }
}

TEST(Sessions, FilteredBlockLookup) {
  for (bool archival : {false, true}) {
    WorkerPool pool(17);
    pool.update(0, true, false);
    pool.update(1, true, true);
    size_t actor_calls = 0;
    const auto reply = [&](size_t node, const api::Function& call) -> Reply {
      ASSERT_EQ(call.get_id(), api::blocks_lookupBlock::ID);
      ASSERT_EQ(node, archival ? 1u : 0u);
      return api::make_object<api::error>(503, "lookup failed");
    };
    TonlibWorker worker({pool, actor_calls, reply});
    auto block = worker.getBlock(-1, ton::shardIdAll, 1, "", "", archival);
    ASSERT_TRUE(block.is_error());
    ASSERT_EQ(block.error().code(), 503);
    ASSERT_EQ(actor_calls, 1u);
  }
}

api::object_ptr<api::tvm_StackEntry> CellEntry(td::Ref<vm::Cell> cell) {
  auto boc = vm::std_boc_serialize(cell).move_as_ok();
  return api::make_object<api::tvm_stackEntryCell>(api::make_object<api::tvm_cell>(boc.as_slice().str()));
}

api::object_ptr<api::tvm_StackEntry> AddressEntry(const block::StdAddress& address) {
  vm::CellBuilder cb;
  CHECK(block::tlb::t_MsgAddressInt.store_std_address(cb, address.workchain, address.addr));
  return CellEntry(cb.finalize());
}

TEST(Sessions, ParentRetryDoesNotMoveNft) {
  const block::StdAddress item(0, td::Bits256::zero());
  td::Bits256 hash;
  hash.as_slice().fill(1);
  const block::StdAddress collection(0, hash);
  for (bool fail_verification : {false, true}) {
    WorkerPool pool(17);
    pool.update(0, true, false);
    size_t actor_calls = 0;
    std::array<std::set<std::int64_t>, 2> ids;
    std::array<size_t, 2> forgets{};
    std::vector<size_t> loads;
    std::vector<size_t> dns;
    const auto reply = [&](size_t node, const api::Function& call) -> Reply {
      if (call.get_id() == api::smc_load::ID) {
        loads.push_back(node);
        if (loads.size() == 2) {
          pool.update(1, true, true);
          return api::make_object<api::error>(503, "collection unavailable");
        }
        const std::int64_t id = node == 0 ? 10 : 20;
        ids[node].insert(id);
        return api::make_object<api::smc_info>(id);
      }
      if (call.get_id() == api::smc_forget::ID) {
        const auto id = static_cast<const api::smc_forget&>(call).id_;
        ASSERT_TRUE(ids[node].contains(id));
        if (++forgets[node] == 1) {
          return api::make_object<api::error>(503, "retry cleanup");
        }
        ids[node].erase(id);
        return api::make_object<api::ok>();
      }
      ASSERT_EQ(call.get_id(), api::smc_runGetMethod::ID);
      const auto& run = static_cast<const api::smc_runGetMethod&>(call);
      ASSERT_TRUE(ids[node].contains(run.id_));
      const auto& name = static_cast<const api::smc_methodIdName&>(*run.method_).name_;
      std::vector<api::object_ptr<api::tvm_StackEntry>> stack;
      if (name == "get_nft_data") {
        for (const auto* number : {"-1", "7"}) {
          stack.push_back(
            api::make_object<api::tvm_stackEntryNumber>(api::make_object<api::tvm_numberDecimal>(number))
          );
        }
        stack.push_back(AddressEntry(collection));
        stack.push_back(AddressEntry(item));
        stack.push_back(CellEntry(vm::CellBuilder().store_long(1, 8).finalize()));
      } else if (name == "get_nft_address_by_index") {
        ASSERT_EQ(node, 1u);
        stack.push_back(AddressEntry(fail_verification ? collection : item));
      } else if (name == "get_nft_content") {
        ASSERT_EQ(node, 1u);
        stack.push_back(CellEntry(vm::CellBuilder().store_long(1, 8).store_bytes("test").finalize()));
      } else if (name == "dnsresolve") {
        dns.push_back(node);
      }
      const int exit_code = stack.empty() ? 1 : 0;
      return api::make_object<api::smc_runResult>(0, std::move(stack), exit_code);
    };
    TonlibWorker worker({pool, actor_calls, reply});
    auto session = std::make_shared<Session>();
    auto result = worker.getTokenData(item.rserialize(true), false, {}, {}, session);
    ASSERT_EQ(result.is_error(), fail_verification);
    ASSERT_TRUE((loads == std::vector<size_t>{0, 0, 1}));
    ASSERT_TRUE(ids[0].empty() && ids[1].empty());
    ASSERT_EQ(forgets[0], 2u);
    ASSERT_EQ(forgets[1], 2u);
    ASSERT_EQ(session->active_workers().front(), 0u);
    if (fail_verification) {
      ASSERT_TRUE(dns.empty());
    } else {
      ASSERT_TRUE(dns == std::vector<size_t>{0});
    }
  }
}

TEST(Sessions, CandidateListsAndUniformSelection) {
  WorkerPool pool(17);
  const auto candidates = [&](std::optional<bool> archival) {
    auto result = pool.get_session({.mode = RequestMode::Broadcast, .archival = archival}, nullptr);
    if (result.is_error()) {
      ASSERT_EQ(result.error().code(), 542);
      return std::vector<size_t>{};
    }
    return result.ok()->active_workers();
  };
  ASSERT_TRUE(candidates({}).empty());
  pool.update(2, true, true);
  pool.update(1, true, false);
  pool.update(0, true, true);
  pool.update(2, true, true);
  ASSERT_TRUE((candidates({}) == std::vector<size_t>{0, 1, 2}));
  ASSERT_TRUE((candidates(true) == std::vector<size_t>{0, 2}));
  ASSERT_TRUE(candidates(false) == std::vector<size_t>{1});

  std::array<int, 3> counts{};
  for (int i = 0; i < 3000; ++i) {
    const auto session = pool.get_session({}, nullptr).move_as_ok();
    ++counts.at(session->active_workers().front());
  }
  for (const auto count : counts) {
    ASSERT_TRUE(count > 800 && count < 1200);
  }

  pool.update(0, false, true);
  pool.update(1, true, true);
  pool.update(2, true, false);
  pool.update(0, false, false);
  ASSERT_TRUE((candidates({}) == std::vector<size_t>{1, 2}));
  ASSERT_TRUE(candidates(true) == std::vector<size_t>{1});
  ASSERT_TRUE(candidates(false) == std::vector<size_t>{2});
  const RequestParameters pinned{.lite_server_indexes = std::vector<size_t>{0}, .archival = false};
  ASSERT_TRUE(pool.get_session(pinned, nullptr).is_error());
  pool.update(0, true, false);
  const auto selected = pool.get_session(pinned, nullptr).move_as_ok();
  ASSERT_EQ(selected->active_workers().front(), 0u);
  ASSERT_TRUE((candidates(false) == std::vector<size_t>{0, 2}));

  const auto multiple = pool.get_session({.mode = RequestMode::Multiple, .clients_number = 5}, nullptr).move_as_ok();
  auto workers = multiple->active_workers();
  std::sort(workers.begin(), workers.end());
  ASSERT_TRUE(workers == candidates({}));
}

TEST(Sessions, RetryAfterLaggingReply) {
  multiclient::AliveCheck check;
  const auto start = multiclient::AliveCheck::Clock::time_point{};
  ASSERT_TRUE(check.begin(start, 10));
  ASSERT_TRUE(!check.begin(start, 10));
  check.finish(false, start);
  for (int i = 1; i < 10; ++i) {
    ASSERT_TRUE(!check.begin(start + i * 1s, 10));
  }
  ASSERT_EQ(check.retry_count, 0u);
  ASSERT_TRUE(check.begin(start + 10s, 10));
  ASSERT_EQ(check.retry_count, 1u);
  check.finish(false, start + 10s);
  ASSERT_TRUE(!check.begin(start + 19s, 10));
  ASSERT_TRUE(check.begin(start + 20s, 10));
  check.finish(true, start + 20s);
  ASSERT_EQ(check.retry_count, 0u);
  ASSERT_TRUE(!check.retry_after);
  ASSERT_TRUE(check.begin(start + 21s, 10));
}
}  // namespace

int main() {
  auto& runner = td::TestsRunner::get_default();
  runner.run_all();
  return runner.any_test_failed() ? 1 : 0;
}
