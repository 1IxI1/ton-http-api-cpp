#include "core/locate_transaction.hpp"

#include <array>

#include "td/utils/tests.h"

namespace {
namespace api = ton::tonlib_api;
namespace locate = ton_http::core::locate;
using locate::Direction;

constexpr std::int64_t kCreatedLt = 100'000'000;
constexpr std::int64_t kAll = static_cast<std::int64_t>(ton::shardIdAll);
constexpr std::int64_t kQuarter = 1LL << 61;
const std::vector<std::int64_t> kShards{kQuarter, 3 * kQuarter, -3 * kQuarter, -kQuarter};
const std::string kAccount(32, '\xff');
const std::string kPeer = "0:" + std::string(64, '1');

std::string Hash(std::int64_t lt) {
  auto hash = std::to_string(lt);
  hash.resize(32, '\0');
  return hash;
}

struct Worker {
  using Id = std::pair<std::string, std::int64_t>;

  explicit Worker(Direction dir, std::int32_t wc = 0) :
      direction(dir),
      workchain(wc),
      address(std::to_string(wc) + ":" + std::string(64, 'f')),
      wanted_lt(dir == Direction::Incoming ? kCreatedLt + 1 : kCreatedLt - 1) {
    blocks[0].emplace_back(kAccount, wanted_lt);
    history.push_back(wanted_lt);
  }

  Direction direction;
  std::int32_t workchain;
  std::string address;
  std::int64_t wanted_lt;
  std::vector<std::int64_t> shards{kAll};
  std::int64_t target_shard = kAll;
  std::optional<std::int64_t> unavailable_shard;
  std::array<std::int32_t, 3> seqnos{1, 2, 3};
  std::array<std::vector<Id>, 3> blocks;
  std::vector<std::int64_t> history;
  std::vector<std::int64_t> lookups;
  std::vector<std::size_t> limits;
  std::size_t calls = 0;
  std::size_t pages = 0;
  std::size_t rows = 0;

  td::Result<api::blocks_getShards::ReturnType> getShards(
    std::optional<std::int32_t>, std::optional<std::int64_t> lt, std::optional<std::int32_t>, std::nullptr_t
  ) {
    calls += 2;  // Masterchain lookup and blocks.getShards.
    ASSERT_EQ(lt.value(), kCreatedLt);
    auto result = api::make_object<api::blocks_shards>();
    result->shards_.push_back(api::make_object<api::ton_blockIdExt>(1, kAll, 1, Hash(1), Hash(2)));
    for (auto shard : shards) {
      result->shards_.push_back(api::make_object<api::ton_blockIdExt>(0, shard, 1, Hash(1), Hash(2)));
    }
    return result;
  }

  td::Result<api::blocks_lookupBlock::ReturnType> lookupBlock(
    std::int32_t wc,
    std::int64_t shard,
    std::optional<std::int32_t> seqno,
    std::optional<std::int64_t> lt,
    std::optional<std::int32_t> utime,
    std::nullptr_t
  ) {
    ++calls;
    lookups.push_back(shard);
    ASSERT_EQ(wc, workchain);
    ASSERT_TRUE(!seqno && !utime && lt);
    if (shard == unavailable_shard) {
      return td::Status::Error(502, "shard lookup failed");
    }
    const auto offset = lt.value() - kCreatedLt;
    ASSERT_EQ(offset % 1'000'000, 0);
    const auto seq = seqnos.at(offset / 1'000'000);
    return api::make_object<api::ton_blockIdExt>(wc, shard, seq, Hash(seq), Hash(seq + 1));
  }

  td::Result<api::blocks_getTransactions::ReturnType> getBlockTransactions(
    std::int32_t wc,
    std::int64_t shard,
    std::int32_t seqno,
    std::size_t count,
    const std::string& root,
    const std::string& file,
    std::optional<std::int64_t> after_lt,
    const std::string& after_account,
    std::optional<bool>,
    std::nullptr_t
  ) {
    ++calls;
    ++pages;
    ASSERT_EQ(wc, workchain);
    ASSERT_EQ(count, 40u);
    ASSERT_EQ(root, Hash(seqno));
    ASSERT_EQ(file, Hash(seqno + 1));
    auto result = api::make_object<api::blocks_transactions>();
    result->incomplete_ = false;
    if (shard != target_shard) {
      return result;
    }
    const auto& ids = blocks.at(seqno - 1);
    auto it = ids.begin();
    if (after_lt) {
      it = std::find(it, ids.end(), Id{after_account, *after_lt});
      ASSERT_TRUE(it != ids.end());
      ++it;
    }
    for (; it != ids.end() && result->transactions_.size() < count; ++it) {
      auto id = api::make_object<api::blocks_shortTxId>();
      id->account_ = it->first;
      id->lt_ = it->second;
      id->hash_ = Hash(it->second);
      result->transactions_.push_back(std::move(id));
    }
    result->incomplete_ = it != ids.end();
    return result;
  }

  td::Result<api::raw_getTransactionsV2::ReturnType> getTransactions(
    const std::string& account,
    std::optional<std::int64_t> from_lt,
    const std::string& hash,
    std::int64_t to_lt,
    std::size_t count,
    std::size_t,
    bool,
    std::optional<bool>,
    std::nullptr_t
  ) {
    ++calls;
    limits.push_back(count);
    ASSERT_EQ(account, address);
    ASSERT_EQ(hash, Hash(from_lt.value()));
    ASSERT_EQ(to_lt, 0);
    auto it = std::find(history.begin(), history.end(), *from_lt);
    ASSERT_TRUE(it != history.end());
    auto result = api::make_object<api::raw_transactions>();
    for (; it != history.end() && result->transactions_.size() < count; ++it) {
      ++rows;
      auto tx = api::make_object<api::raw_transaction>();
      tx->transaction_id_ = api::make_object<api::internal_transactionId>(*it, Hash(*it));
      auto msg = api::make_object<api::raw_message>();
      msg->created_lt_ = *it == wanted_lt ? kCreatedLt : kCreatedLt + 1;
      if (direction == Direction::Incoming) {
        msg->source_ = api::make_object<api::accountAddress>(kPeer);
        tx->in_msg_ = std::move(msg);
      } else {
        msg->destination_ = api::make_object<api::accountAddress>(kPeer);
        tx->out_msgs_.push_back(std::move(msg));
      }
      result->transactions_.push_back(std::move(tx));
    }
    if (it != history.end()) {
      result->previous_transaction_id_ = api::make_object<api::internal_transactionId>(*it, Hash(*it));
    }
    return result;
  }

  auto Find() {
    const bool incoming = direction == Direction::Incoming;
    return locate::FindTransaction(
      *this, nullptr, direction, incoming ? kPeer : address, incoming ? address : kPeer, kCreatedLt
    );
  }

  void CheckFound() {
    auto result = Find().move_as_ok();
    ASSERT_EQ(result->transactions_.size(), 1u);
    ASSERT_EQ(result->transactions_[0]->transaction_id_->lt_, wanted_lt);
    ASSERT_EQ(result->previous_transaction_id_->lt_, 0);
  }
};

TEST(Locate, AccountShardFirst) {
  for (auto direction : {Direction::Incoming, Direction::Outgoing}) {
    Worker worker(direction);
    worker.shards = kShards;
    worker.target_shard = kShards.back();
    worker.CheckFound();
    ASSERT_EQ(worker.lookups.front(), kShards.back());
    ASSERT_EQ(worker.calls, 5u);
  }
}

TEST(Locate, MasterchainDoesNotReadBasechainShards) {
  for (auto direction : {Direction::Incoming, Direction::Outgoing}) {
    for (const auto& shards : {std::vector<std::int64_t>{kAll}, kShards}) {
      Worker worker(direction, ton::masterchainId);
      worker.shards = shards;
      worker.CheckFound();
      ASSERT_EQ(worker.lookups.front(), kAll);
      ASSERT_EQ(worker.calls, 3u);
    }
  }
}

TEST(Locate, FallbackAndRepeatedBlock) {
  Worker worker(Direction::Incoming);
  worker.shards = kShards;
  worker.target_shard = kShards.front();
  worker.seqnos = {1, 1, 1};
  worker.CheckFound();
  ASSERT_EQ(worker.lookups.size(), 4u);
  ASSERT_EQ(worker.lookups.front(), kShards.back());
  ASSERT_EQ(worker.lookups.back(), kShards.front());
  ASSERT_EQ(worker.pages, 2u);
}

TEST(Locate, UnavailableShardKeepsFallbackAndOriginalError) {
  Worker worker(Direction::Outgoing);
  worker.shards = kShards;
  worker.unavailable_shard = kShards.back();
  worker.target_shard = kShards.front();
  worker.CheckFound();
  ASSERT_EQ(worker.lookups.size(), 2u);

  worker.blocks[0].clear();
  auto failure = worker.Find();
  ASSERT_TRUE(failure.is_error());
  ASSERT_EQ(failure.error().code(), 502);
  worker.unavailable_shard.reset();
  auto miss = worker.Find();
  ASSERT_TRUE(miss.is_error());
  ASSERT_EQ(miss.error().code(), 404);
}

TEST(Locate, AccountStartsOnSecondPageOrSpansPages) {
  for (auto direction : {Direction::Incoming, Direction::Outgoing}) {
    for (int other_count : {40, 39}) {
      Worker worker(direction);
      auto& ids = worker.blocks[0];
      ids.clear();
      for (int i = 0; i < other_count; ++i) {
        ids.emplace_back(std::string(32, static_cast<char>(i + 1)), i + 1);
      }
      const auto count = other_count == 40 ? 1 : 11;
      worker.history.clear();
      for (int i = 0; i < count; ++i) {
        ids.emplace_back(kAccount, worker.wanted_lt + i);
        worker.history.push_back(worker.wanted_lt + count - 1 - i);
      }
      worker.CheckFound();
      ASSERT_EQ(worker.pages, 2u);
      ASSERT_EQ(worker.rows, static_cast<std::size_t>(count));
    }
  }
}

TEST(Locate, OldestTransactionInEitherOrder) {
  for (auto direction : {Direction::Incoming, Direction::Outgoing}) {
    for (bool reverse : {true, false}) {
      Worker worker(direction);
      auto& ids = worker.blocks[0];
      for (int i = 1; i < 11; ++i) {
        ids.emplace_back(kAccount, worker.wanted_lt + i);
        worker.history.insert(worker.history.begin(), worker.wanted_lt + i);
      }
      if (reverse) {
        std::reverse(ids.begin(), ids.end());
      }
      worker.CheckFound();
      ASSERT_EQ(worker.limits.front(), 11u);
      ASSERT_EQ(worker.rows, 11u);
    }
  }
}

TEST(Locate, BinaryAccountAndLatestLt) {
  Worker worker(Direction::Incoming);
  auto& ids = worker.blocks[0];
  ids.clear();
  for (int i = 1; i <= 37; ++i) {
    ids.emplace_back(std::string(32, '\0'), i);
  }
  ids.emplace_back(kAccount.substr(0, 31), worker.wanted_lt + 2);
  ids.emplace_back(kAccount, worker.wanted_lt);
  ids.emplace_back(kAccount, worker.wanted_lt + 1);
  worker.history.insert(worker.history.begin(), worker.wanted_lt + 1);
  worker.CheckFound();
  ASSERT_EQ(worker.rows, 2u);
  ASSERT_EQ(worker.pages, 1u);
}

TEST(Locate, AdjacentBlocksShareCheckedHistory) {
  Worker worker(Direction::Incoming);
  worker.wanted_lt = kCreatedLt + 12;
  worker.history.clear();
  for (int i = 12; i > 0; --i) {
    worker.history.push_back(kCreatedLt + i);
  }
  for (int i = 0; i < 3; ++i) {
    worker.blocks[i] = {{kAccount, kCreatedLt + 10 + i}};
  }
  worker.CheckFound();
  ASSERT_TRUE((worker.limits == std::vector<std::size_t>{10, 1, 1}));
  ASSERT_EQ(worker.rows, 12u);
}

TEST(Locate, GapResumesFromPredecessor) {
  Worker worker(Direction::Incoming);
  worker.wanted_lt = kCreatedLt + 11;
  worker.history.clear();
  for (int i = 12; i > 0; --i) {
    worker.history.push_back(kCreatedLt + i);
  }
  worker.blocks[0] = {{kAccount, kCreatedLt + 10}};
  worker.blocks[1] = {{kAccount, kCreatedLt + 12}};
  worker.CheckFound();
  ASSERT_TRUE((worker.limits == std::vector<std::size_t>{10, 1, 9}));
  ASSERT_EQ(worker.rows, 20u);
}
}  // namespace

int main() {
  auto& runner = td::TestsRunner::get_default();
  runner.run_all();
  return runner.any_test_failed() ? 1 : 0;
}
