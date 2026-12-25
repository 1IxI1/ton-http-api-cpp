#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "auto/tl/tonlib_api.h"
#include "block/block.h"
#include "td/utils/Status.h"
#include "ton/ton-shard.h"

namespace ton_http::core::locate {
namespace api = ton::tonlib_api;

enum class Direction { Incoming, Outgoing };

td::Result<std::vector<std::int64_t>> Shards(
  auto& worker, const auto& session, const block::StdAddress& account, std::int64_t created_lt
) {
  if (account.workchain == ton::masterchainId) {
    return std::vector<std::int64_t>{static_cast<std::int64_t>(ton::shardIdAll)};
  }
  TRY_RESULT_PREFIX(
    shards, worker.getShards(std::nullopt, created_lt, std::nullopt, session), "failed to get shards at created_lt: "
  );
  std::vector<std::int64_t> ids;
  for (const auto& shard : shards->shards_) {
    if (shard->workchain_ == account.workchain) {
      ids.push_back(shard->shard_);
    }
  }
  // The shard map can change between message creation and delivery. Keep the other shards as fallbacks.
  const auto prefix = ton::extract_addr_prefix(account.workchain, account.addr);
  const auto preferred = std::find_if(ids.begin(), ids.end(), [&](std::int64_t id) {
    return ton::shard_contains(ton::ShardIdFull{account.workchain, static_cast<ton::ShardId>(id)}, prefix);
  });
  if (preferred != ids.end()) {
    std::rotate(ids.begin(), preferred, preferred + 1);
  }
  return ids;
}

struct Candidates {
  api::object_ptr<api::blocks_shortTxId> latest;
  std::size_t count = 0;
};

td::Result<Candidates> FindCandidates(
  auto& worker, const auto& session, const api::ton_blockIdExt& block, td::Slice account
) {
  constexpr std::size_t kPageSize = 40;
  const std::string_view key(account.data(), account.size());
  Candidates result;
  std::optional<std::int64_t> after_lt;
  std::string after_account;
  for (;;) {
    TRY_RESULT_PREFIX(
      page,
      worker.getBlockTransactions(
        block.workchain_,
        block.shard_,
        block.seqno_,
        kPageSize,
        block.root_hash_,
        block.file_hash_,
        after_lt,
        after_account,
        std::nullopt,
        session
      ),
      "failed to get transactions for block: "
    );
    if (page->incomplete_) {
      // Save the cursor before moving the last ID, which can itself be the latest candidate.
      if (page->transactions_.empty() || page->transactions_.back()->account_.size() != key.size()) {
        return td::Status::Error("invalid block transaction continuation cursor");
      }
      const auto& last = page->transactions_.back();
      after_lt = last->lt_;
      after_account = last->account_;
    }
    for (auto& tx : page->transactions_) {
      if (tx->account_.size() == key.size() && tx->account_ == key) {
        ++result.count;
        if (!result.latest || tx->lt_ > result.latest->lt_) {
          result.latest = std::move(tx);
        }
      }
    }
    // getBlockTransactions advances in account order; an account can span several pages.
    if (!page->incomplete_ || after_account > key) {
      return result;
    }
  }
}

inline td::Result<bool> Matches(
  const api::raw_transaction& tx, Direction direction, const block::StdAddress& peer, std::int64_t created_lt
) {
  const auto matches = [&](const api::object_ptr<api::raw_message>& msg) -> td::Result<bool> {
    if (!msg || msg->created_lt_ != created_lt) {
      return false;
    }
    const bool incoming = direction == Direction::Incoming;
    const auto& address = incoming ? msg->source_ : msg->destination_;
    if (!address || address->account_address_.empty()) {
      return false;
    }
    const auto* error = incoming ? "failed to parse source address: " : "failed to parse destination address: ";
    TRY_RESULT_PREFIX(parsed, block::StdAddress::parse(address->account_address_), error);
    return parsed.workchain == peer.workchain && parsed.addr == peer.addr;
  };
  if (direction == Direction::Incoming) {
    return matches(tx.in_msg_);
  }
  for (const auto& message : tx.out_msgs_) {
    TRY_RESULT(found, matches(message));
    if (found) {
      return true;
    }
  }
  return false;
}

struct AccountHistory {
  const std::string& address;
  const block::StdAddress& peer;
  Direction direction;
  std::int64_t created_lt;
  api::object_ptr<api::internal_transactionId> checked_head = nullptr;

  td::Result<api::object_ptr<api::raw_transaction>> Find(
    auto& worker, const auto& session, const Candidates& candidates
  ) {
    constexpr std::size_t kMinHistory = 10;
    std::size_t remaining = std::max(candidates.count, kMinHistory);
    auto lt = candidates.latest->lt_;
    auto hash = candidates.latest->hash_;
    // On a later block, read just its transactions first. The cursor must link to the exact
    // previously checked history before we can omit the rest of the ten-transaction window.
    auto count = checked_head && lt > checked_head->lt_ ? candidates.count : remaining;
    api::object_ptr<api::internal_transactionId> head;
    while (remaining) {
      TRY_RESULT_PREFIX(
        history,
        worker.getTransactions(address, lt, hash, 0, count, 30, true, std::nullopt, session),
        "failed to get candidate transactions: "
      );
      if (history->transactions_.empty()) {
        head.reset();
        break;
      }
      for (auto& tx : history->transactions_) {
        TRY_RESULT(found, Matches(*tx, direction, peer, created_lt));
        if (found) {
          return std::move(tx);
        }
      }
      if (!head) {
        head = std::move(history->transactions_.front()->transaction_id_);
      }
      remaining -= history->transactions_.size();
      const auto& next = history->previous_transaction_id_;
      if (!remaining || !next || !next->lt_ ||
          (checked_head && next->lt_ == checked_head->lt_ && next->hash_ == checked_head->hash_)) {
        break;
      }
      lt = next->lt_;
      hash = next->hash_;
      count = remaining;
    }
    checked_head = std::move(head);
    return api::object_ptr<api::raw_transaction>{};
  }
};

td::Result<api::raw_getTransactionsV2::ReturnType> FindTransaction(
  auto& worker,
  const auto& session,
  Direction direction,
  const std::string& source,
  const std::string& destination,
  std::int64_t created_lt
) {
  TRY_RESULT_PREFIX(src, block::StdAddress::parse(source), "failed to parse source: ");
  TRY_RESULT_PREFIX(dest, block::StdAddress::parse(destination), "failed to parse destination: ");
  const bool incoming = direction == Direction::Incoming;
  const auto& account = incoming ? dest : src;
  AccountHistory history{incoming ? destination : source, incoming ? src : dest, direction, created_lt};
  TRY_RESULT(shards, Shards(worker, session, account, created_lt));

  std::set<std::tuple<std::int64_t, std::int32_t, std::string, std::string>> visited;
  auto lookup_error = td::Status::OK();
  for (const auto shard : shards) {
    for (int i = 0; i < (incoming ? 3 : 1); ++i) {
      const auto offset = 1'000'000 * i;
      if (created_lt > std::numeric_limits<std::int64_t>::max() - offset) {
        break;
      }
      auto lookup =
        worker.lookupBlock(account.workchain, shard, std::nullopt, created_lt + offset, std::nullopt, session);
      if (lookup.is_error()) {
        // A shard from the earlier map may no longer resolve after a split or merge.
        // Preserve the first lookup failure if none of the remaining shards yields the message.
        if (lookup_error.is_ok()) {
          lookup_error = lookup.move_as_error();
        }
        break;
      }
      auto block = lookup.move_as_ok();
      if (block->workchain_ != account.workchain ||
          !visited.emplace(block->shard_, block->seqno_, block->root_hash_, block->file_hash_).second) {
        continue;
      }
      TRY_RESULT(candidates, FindCandidates(worker, session, *block, account.addr.as_slice()));
      if (!candidates.latest) {
        continue;
      }

      TRY_RESULT(tx, history.Find(worker, session, candidates));
      if (tx) {
        auto result = api::make_object<api::raw_transactions>();
        result->transactions_.push_back(std::move(tx));
        result->previous_transaction_id_ =
          api::make_object<api::internal_transactionId>(0, td::Bits256::zero().as_slice().str());
        return result;
      }
    }
  }
  if (lookup_error.is_error()) {
    return td::Status::Error(
      lookup_error.code(), "failed to lookup block by given lt: " + lookup_error.message().str()
    );
  }
  return td::Status::Error(404, "transaction was not found");
}

}  // namespace ton_http::core::locate
