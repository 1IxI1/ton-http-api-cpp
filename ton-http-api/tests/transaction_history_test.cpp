#include "core/transaction_history.h"

#include <numeric>
#include <vector>

#include "td/utils/tests.h"

namespace {
namespace tx_history = ton_http::core::history;
namespace api = ton::tonlib_api;
using Page = api::raw_getTransactionsV2::ReturnType;

std::string Hash(std::int64_t lt) {
  auto hash = lt == 0 ? std::string{} : std::to_string(lt);
  hash.resize(32, '\0');
  return hash;
}

auto Id(std::int64_t lt) {
  return api::make_object<api::internal_transactionId>(lt, Hash(lt));
}

void CheckId(const api::object_ptr<api::internal_transactionId>& id, std::int64_t lt) {
  ASSERT_TRUE(id != nullptr);
  ASSERT_EQ(id->lt_, lt);
  ASSERT_EQ(id->hash_, Hash(lt));
}

struct History {
  std::vector<std::int64_t> lts;
  std::size_t reply_limit = tx_history::kPageSize;
  int state_reads = 0;
  std::vector<std::size_t> requests;

  td::Result<api::raw_getAccountState::ReturnType> State() {
    ++state_reads;
    auto state = api::make_object<api::raw_fullAccountState>();
    state->last_transaction_id_ = Id(lts.empty() ? 0 : lts.front());
    return std::move(state);
  }

  td::Result<Page> Fetch(const tx_history::PageRequest& request) {
    requests.push_back(request.count);
    auto it = std::find(lts.begin(), lts.end(), request.cursor.lt_);
    if (it == lts.end() || Hash(*it) != request.cursor.hash_) {
      return td::Status::Error(400, "unknown transaction");
    }
    auto page = api::make_object<api::raw_transactions>();
    while (it != lts.end() && page->transactions_.size() < std::min(request.count, reply_limit)) {
      auto tx = api::make_object<api::raw_transaction>();
      tx->transaction_id_ = Id(*it++);
      page->transactions_.push_back(std::move(tx));
    }
    page->previous_transaction_id_ = Id(it == lts.end() ? 0 : *it);
    return std::move(page);
  }

  td::Result<Page> Read(std::size_t limit, std::int64_t to_lt, const api::internal_transactionId* from = nullptr) {
    return tx_history::read(
      from ? std::optional<std::int64_t>{from->lt_} : std::nullopt,
      from ? from->hash_ : "",
      to_lt,
      limit,
      tx_history::kPageSize,
      std::nullopt,
      [&] { return State(); },
      [&](const auto& request) { return Fetch(request); }
    );
  }
};

TEST(TransactionHistory, PollAndPageBoundaries) {
  for (auto bound : {12, 13}) {
    History history{{12, 10, 7}};
    auto result = history.Read(10, bound).move_as_ok();
    ASSERT_EQ(history.state_reads, 1);
    ASSERT_TRUE(history.requests.empty());
    ASSERT_TRUE(result->transactions_.empty());
    CheckId(result->previous_transaction_id_, 12);
  }
  History empty;
  auto result = empty.Read(10, 0).move_as_ok();
  ASSERT_EQ(empty.state_reads, 1);
  ASSERT_TRUE(empty.requests.empty());
  ASSERT_TRUE(result->transactions_.empty());
  CheckId(result->previous_transaction_id_, 0);

  History short_pages{{12, 10, 7, 3, 1}, 2};
  result = short_pages.Read(10, 7).move_as_ok();
  ASSERT_EQ(short_pages.requests.size(), 1u);
  ASSERT_EQ(result->transactions_.size(), 2u);
  CheckId(result->previous_transaction_id_, 7);
}

TEST(TransactionHistory, VerifyCallerCursorEvenAtBound) {
  History history{{12, 10, 7}};
  auto from = Id(10);
  auto result = history.Read(2, 10, from.get()).move_as_ok();
  ASSERT_TRUE(result->transactions_.empty());
  CheckId(result->previous_transaction_id_, 10);
  from->hash_ = Hash(12);
  ASSERT_TRUE(history.Read(2, 11, from.get()).is_error());
  ASSERT_EQ(history.state_reads, 0);
  ASSERT_EQ(history.requests.size(), 2u);
}

TEST(TransactionHistory, ResumeAtFirstExcludedTransaction) {
  for (auto limit : {2, 4}) {
    for (auto bound : {7, 8}) {
      History history{{12, 10, 7, 3, 1}};
      auto first = history.Read(limit, bound).move_as_ok();
      ASSERT_EQ(first->transactions_.size(), 2u);
      CheckId(first->previous_transaction_id_, 7);
      auto rest = history.Read(5, 0, first->previous_transaction_id_.get()).move_as_ok();
      CheckId(rest->previous_transaction_id_, 0);
      ASSERT_EQ(history.state_reads, 1);
      ASSERT_EQ(rest->transactions_.size(), 3u);
      std::size_t index = 0;
      for (const auto* page : {first.get(), rest.get()}) {
        for (const auto& tx : page->transactions_) {
          CheckId(tx->transaction_id_, history.lts[index++]);
        }
      }
    }
  }
}

TEST(TransactionHistory, PageSizeAndOrder) {
  for (std::size_t limit : {10, 11, 256, 257, 1000}) {
    for (std::size_t reply_limit : {256, 7}) {
      History history{std::vector<std::int64_t>(1001), reply_limit};
      std::iota(history.lts.rbegin(), history.lts.rend(), 1);
      auto result = history.Read(limit, 0).move_as_ok();
      ASSERT_EQ(result->transactions_.size(), limit);
      ASSERT_EQ(history.requests.size(), (limit + reply_limit - 1) / reply_limit);
      for (std::size_t i = 0; i < history.requests.size(); ++i) {
        const auto expected = std::min<std::size_t>(256, limit - i * reply_limit);
        ASSERT_EQ(history.requests[i], expected);
      }
      for (std::size_t i = 0; i < limit; ++i) {
        CheckId(result->transactions_[i]->transaction_id_, history.lts[i]);
      }
      CheckId(result->previous_transaction_id_, history.lts[limit]);
    }
  }
}

TEST(TransactionHistory, PageConsistency) {
  History history{{12, 10}};
  const auto read = [&](auto change_page) {
    return tx_history::read(
      12,
      Hash(12),
      0,
      1,
      tx_history::kPageSize,
      std::nullopt,
      [&] { return history.State(); },
      [&](const auto& request) -> td::Result<Page> {
        auto page = history.Fetch(request).move_as_ok();
        change_page(*page);
        return std::move(page);
      }
    );
  };
  ASSERT_TRUE(read([](auto& page) { page.transactions_.clear(); }).is_error());
  ASSERT_TRUE(read([](auto& page) { page.previous_transaction_id_ = Id(12); }).is_error());
  auto oversized = read([](auto& page) {
    auto extra = api::make_object<api::raw_transaction>();
    extra->transaction_id_ = Id(10);
    page.transactions_.push_back(std::move(extra));
  });
  ASSERT_TRUE(oversized.is_error());
  auto terminal = read([](auto& page) { page.previous_transaction_id_.reset(); }).move_as_ok();
  CheckId(terminal->previous_transaction_id_, 0);
}

TEST(TransactionHistory, ArchivalSelectionAndRetry) {
  for (auto archival : {std::optional<bool>{}, std::optional<bool>{false}, std::optional<bool>{true}}) {
    History history{{12, 10}};
    std::vector<int> attempts;
    // Node 0 has pruned this page. Node 1 is archival. Prefer 0 when both are eligible.
    auto dispatch = [&](const tx_history::PageRequest& request) -> td::Result<Page> {
      ASSERT_TRUE(request.archival == archival);
      ASSERT_EQ(request.retry_archival(), !archival.has_value());
      if (!request.archival.value_or(false)) {
        attempts.push_back(0);
        if (!request.retry_archival()) {
          return td::Status::Error(500, "page pruned");
        }
      }
      attempts.push_back(1);
      return history.Fetch(request);
    };
    auto result = tx_history::read(
      12, Hash(12), 0, 2, tx_history::kPageSize, archival, [&] { return history.State(); }, dispatch
    );
    ASSERT_EQ(history.state_reads, 0);
    ASSERT_EQ(result.is_ok(), archival.value_or(true));
    if (!archival.has_value()) {
      ASSERT_TRUE((attempts == std::vector<int>{0, 1}));
    } else {
      ASSERT_TRUE(attempts == std::vector<int>{*archival ? 1 : 0});
    }
  }
}
}  // namespace

int main() {
  auto& runner = td::TestsRunner::get_default();
  runner.run_all();
  return runner.any_test_failed() ? 1 : 0;
}
