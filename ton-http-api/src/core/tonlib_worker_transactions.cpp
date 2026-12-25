#include "tonlib_worker.h"
#include "locate_transaction.hpp"
#include "utils/common.hpp"

namespace ton_http::core {
namespace {

bool IsBlockCursorAfter(
  const tonlib_api::blocks_accountTransactionId& cursor,
  const std::string& previous_account,
  std::int64_t previous_lt
) {
  // Block transactions are ordered by account, then unsigned logical time.
  return cursor.account_ > previous_account ||
         (cursor.account_ == previous_account &&
          static_cast<std::uint64_t>(cursor.lt_) > static_cast<std::uint64_t>(previous_lt));
}

}  // namespace

td::Result<tonlib_api::blocks_getTransactions::ReturnType> TonlibWorker::raw_getBlockTransactions(
  const tonlib_api::object_ptr<tonlib_api::ton_blockIdExt>& blk_id,
  size_t count,
  tonlib_api::object_ptr<tonlib_api::blocks_accountTransactionId>&& after,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getTransactions>{
    .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
    .request_creator =
      [w = blk_id->workchain_,
       sh = blk_id->shard_,
       s = blk_id->seqno_,
       r = blk_id->root_hash_,
       f = blk_id->file_hash_,
       c = count] {
        std::int32_t mode = 7;
        return tonlib_api::make_object<tonlib_api::blocks_getTransactions>(
          tonlib_api::make_object<tonlib_api::ton_blockIdExt>(w, sh, s, r, f), mode, c, nullptr
        );
      },
    .session = session
  };
  if (after) {
    request.request_creator = [w = blk_id->workchain_,
                               sh = blk_id->shard_,
                               s = blk_id->seqno_,
                               r = blk_id->root_hash_,
                               f = blk_id->file_hash_,
                               a = after->account_,
                               l = after->lt_,
                               c = count] {
      std::int32_t mode = 7 + 128;
      return tonlib_api::make_object<tonlib_api::blocks_getTransactions>(
        tonlib_api::make_object<tonlib_api::ton_blockIdExt>(w, sh, s, r, f),
        mode,
        c,
        tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(a, l)
      );
    };
  }
  return send_request_function(std::move(request), !archival.has_value());
}
td::Result<tonlib_api::blocks_getTransactionsExt::ReturnType> TonlibWorker::raw_getBlockTransactionsExt(
  const tonlib_api::object_ptr<tonlib_api::ton_blockIdExt>& blk_id,
  size_t count,
  tonlib_api::object_ptr<tonlib_api::blocks_accountTransactionId>&& after,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getTransactionsExt>{
    .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
    .request_creator =
      [w = blk_id->workchain_,
       sh = blk_id->shard_,
       s = blk_id->seqno_,
       r = blk_id->root_hash_,
       f = blk_id->file_hash_,
       c = count] {
        std::int32_t mode = 7;
        return tonlib_api::make_object<tonlib_api::blocks_getTransactionsExt>(
          tonlib_api::make_object<tonlib_api::ton_blockIdExt>(w, sh, s, r, f), mode, c, nullptr
        );
      },
    .session = session
  };
  if (after) {
    request.request_creator = [w = blk_id->workchain_,
                               sh = blk_id->shard_,
                               s = blk_id->seqno_,
                               r = blk_id->root_hash_,
                               f = blk_id->file_hash_,
                               a = after->account_,
                               l = after->lt_,
                               c = count] {
      std::int32_t mode = 7 + 128;
      return tonlib_api::make_object<tonlib_api::blocks_getTransactionsExt>(
        tonlib_api::make_object<tonlib_api::ton_blockIdExt>(w, sh, s, r, f),
        mode,
        c,
        tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(a, l)
      );
    };
  }
  return send_request_function(std::move(request), !archival.has_value());
}
td::Result<tonlib_api::raw_getTransactions::ReturnType> TonlibWorker::raw_getTransactions(
  const std::string& account_address,
  const std::int64_t& from_transaction_lt,
  const std::string& from_transaction_hash,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::raw_getTransactions>{
    .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
    .request_creator =
      [a = account_address, fl = from_transaction_lt, fh = from_transaction_hash] {
        return tonlib_api::make_object<tonlib_api::raw_getTransactions>(
          nullptr,
          tonlib_api::make_object<tonlib_api::accountAddress>(a),
          tonlib_api::make_object<tonlib_api::internal_transactionId>(fl, fh)
        );
      },
    .session = session
  };
  return send_request_function(std::move(request), !archival.has_value());
}
td::Result<tonlib_api::raw_getTransactionsV2::ReturnType> TonlibWorker::raw_getTransactionsV2(
  const std::string& account_address,
  const std::int64_t& from_transaction_lt,
  const std::string& from_transaction_hash,
  size_t count,
  bool try_decode_messages,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::raw_getTransactionsV2>{
    .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
    .request_creator =
      [a = account_address, fl = from_transaction_lt, fh = from_transaction_hash, c = count, dm = try_decode_messages] {
        return tonlib_api::make_object<tonlib_api::raw_getTransactionsV2>(
          nullptr,
          tonlib_api::make_object<tonlib_api::accountAddress>(a),
          tonlib_api::make_object<tonlib_api::internal_transactionId>(fl, fh),
          c,
          dm
        );
      },
    .session = session
  };
  return send_request_function(std::move(request), !archival.has_value());
}
td::Result<tonlib_api::blocks_getTransactions::ReturnType> TonlibWorker::getBlockTransactions(
  const std::int32_t& workchain,
  const std::int64_t& shard,
  const std::int32_t& seqno,
  size_t count,
  const std::string& root_hash,
  const std::string& file_hash,
  const std::optional<std::int64_t>& after_lt,
  const std::string& after_hash,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  if (session == nullptr) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, nullptr), "failed to get session: ");
  } else if (!session->is_valid()) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, std::move(session)), "failed to get session: ");
  }

  tonlib_api::object_ptr<tonlib_api::ton_blockIdExt> blk_id = nullptr;
  if (!root_hash.empty() && !file_hash.empty()) {
    blk_id = tonlib_api::make_object<tonlib_api::ton_blockIdExt>(workchain, shard, seqno, root_hash, file_hash);
  } else {
    TRY_RESULT_ASSIGN(blk_id, lookupBlock(workchain, shard, seqno, std::nullopt, std::nullopt, session));
  }

  tonlib_api::object_ptr<tonlib_api::blocks_accountTransactionId> after;
  if (after_lt.has_value()) {
    after = tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(after_hash, after_lt.value());
  } else {
    const std::string zero_hash = td::Bits256::zero().as_slice().str();
    after = tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(zero_hash, 0);
  }

  size_t left_count = count;
  bool is_finished = false;

  tonlib_api::object_ptr<tonlib_api::blocks_transactions> txs =
    tonlib_api::make_object<tonlib_api::blocks_transactions>(
      nullptr, 0, true, std::vector<tonlib_api::object_ptr<tonlib_api::blocks_shortTxId>>{}
    );
  txs->transactions_.reserve(count);
  while (!is_finished) {
    constexpr size_t CHUNK_SIZE = 256;
    size_t chunk_size = (left_count > CHUNK_SIZE ? CHUNK_SIZE : left_count);
    const auto previous_account = after->account_;
    const auto previous_lt = after->lt_;
    TRY_RESULT(local, raw_getBlockTransactions(blk_id, chunk_size, std::move(after), archival, session));

    if (local->transactions_.size() > chunk_size) {
      return td::Status::Error("getBlockTransactions returned more transactions than requested");
    }
    if (chunk_size != 0 && local->incomplete_ && local->transactions_.empty()) {
      return td::Status::Error("getBlockTransactions returned an empty incomplete page");
    }
    txs->id_ = std::move(local->id_);
    txs->incomplete_ = local->incomplete_;
    left_count -= local->transactions_.size();
    if (!local->transactions_.empty()) {
      auto last_idx = local->transactions_.size() - 1;
      after = tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(
        local->transactions_[last_idx]->account_, local->transactions_[last_idx]->lt_
      );
      if (!IsBlockCursorAfter(*after, previous_account, previous_lt)) {
        return td::Status::Error("getBlockTransactions pagination cursor did not advance");
      }
    }

    std::ranges::copy(
      std::make_move_iterator(local->transactions_.begin()),
      std::make_move_iterator(local->transactions_.end()),
      std::back_inserter(txs->transactions_)
    );
    is_finished = left_count == 0 || !local->incomplete_;
  }
  txs->req_count_ = static_cast<std::int32_t>(count);
  return std::move(txs);
}
td::Result<tonlib_api::blocks_getTransactionsExt::ReturnType> TonlibWorker::getBlockTransactionsExt(
  const std::int32_t& workchain,
  const std::int64_t& shard,
  const std::int32_t& seqno,
  size_t count,
  const std::string& root_hash,
  const std::string& file_hash,
  const std::optional<std::int64_t>& after_lt,
  const std::string& after_hash,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  if (session == nullptr) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, nullptr), "failed to get session: ");
  } else if (!session->is_valid()) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, std::move(session)), "failed to get session: ");
  }

  tonlib_api::object_ptr<tonlib_api::ton_blockIdExt> blk_id = nullptr;
  if (!root_hash.empty() && !file_hash.empty()) {
    blk_id = tonlib_api::make_object<tonlib_api::ton_blockIdExt>(workchain, shard, seqno, root_hash, file_hash);
  } else {
    TRY_RESULT_ASSIGN(blk_id, lookupBlock(workchain, shard, seqno, std::nullopt, std::nullopt, session));
  }

  tonlib_api::object_ptr<tonlib_api::blocks_accountTransactionId> after;
  if (after_lt.has_value()) {
    after = tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(after_hash, after_lt.value());
  } else {
    const std::string zero_hash = td::Bits256::zero().as_slice().str();
    after = tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(zero_hash, 0);
  }

  size_t left_count = count;
  bool is_finished = false;

  tonlib_api::object_ptr<tonlib_api::blocks_transactionsExt> txs =
    tonlib_api::make_object<tonlib_api::blocks_transactionsExt>(
      nullptr, 0, true, std::vector<tonlib_api::object_ptr<tonlib_api::raw_transaction>>{}
    );
  txs->transactions_.reserve(count);
  while (!is_finished) {
    constexpr size_t CHUNK_SIZE = 256;
    size_t chunk_size = (left_count > CHUNK_SIZE ? CHUNK_SIZE : left_count);
    const auto previous_account = after->account_;
    const auto previous_lt = after->lt_;
    TRY_RESULT(local, raw_getBlockTransactionsExt(blk_id, chunk_size, std::move(after), archival, session));
    if (local->transactions_.size() > chunk_size) {
      return td::Status::Error("getBlockTransactionsExt returned more transactions than requested");
    }
    if (chunk_size != 0 && local->incomplete_ && local->transactions_.empty()) {
      return td::Status::Error("getBlockTransactionsExt returned an empty incomplete page");
    }
    txs->id_ = std::move(local->id_);
    txs->incomplete_ = local->incomplete_;
    left_count -= local->transactions_.size();
    if (!local->transactions_.empty()) {
      auto last_idx = local->transactions_.size() - 1;
      TRY_RESULT(std_address, block::StdAddress::parse(local->transactions_[last_idx]->address_->account_address_));
      after = tonlib_api::make_object<tonlib_api::blocks_accountTransactionId>(
        std_address.addr.as_slice().str(), local->transactions_[last_idx]->transaction_id_->lt_
      );
      if (!IsBlockCursorAfter(*after, previous_account, previous_lt)) {
        return td::Status::Error("getBlockTransactionsExt pagination cursor did not advance");
      }
    }

    std::ranges::copy(
      std::make_move_iterator(local->transactions_.begin()),
      std::make_move_iterator(local->transactions_.end()),
      std::back_inserter(txs->transactions_)
    );
    is_finished = left_count == 0 || !local->incomplete_;
  }
  txs->req_count_ = static_cast<std::int32_t>(count);
  return std::move(txs);
}
td::Result<tonlib_api::raw_getTransactionsV2::ReturnType> TonlibWorker::getTransactions(
  const std::string& account_address,
  std::optional<std::int64_t> from_transaction_lt,
  std::string from_transaction_hash,
  std::int64_t to_transaction_lt,
  size_t count,
  size_t chunk_size,
  bool try_decode_messages,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  if (chunk_size == 0) {
    return td::Status::Error("getTransactions chunk size must be positive");
  }
  if (session == nullptr) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, nullptr), "failed to get session: ");
  } else if (!session->is_valid()) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, std::move(session)), "failed to get session: ");
  }

  if (!(from_transaction_lt.has_value() && !from_transaction_hash.empty())) {
    TRY_RESULT(account_state, getAddressInformation(account_address, std::nullopt, session));
    from_transaction_lt = account_state->last_transaction_id_->lt_;
    from_transaction_hash = account_state->last_transaction_id_->hash_;
  }

  bool reach_lt = false;
  size_t tx_count = 0;
  auto current_lt = from_transaction_lt.value();
  auto current_hash = from_transaction_hash;

  tonlib_api::object_ptr<tonlib_api::raw_transactions> txs = tonlib_api::make_object<tonlib_api::raw_transactions>();
  while (!reach_lt && tx_count < count) {
    size_t local_chunk_size = (count - tx_count > chunk_size ? chunk_size : count - tx_count);
    TRY_RESULT(
      local,
      raw_getTransactionsV2(
        account_address, current_lt, current_hash, local_chunk_size, try_decode_messages, archival, session
      )
    );
    if (local->transactions_.size() > local_chunk_size) {
      return td::Status::Error("getTransactions returned more transactions than requested");
    }
    if (const auto& next_tx = local->previous_transaction_id_; next_tx && next_tx->lt_ != 0) {
      if (local->transactions_.empty()) {
        return td::Status::Error("getTransactions returned an empty page with a continuation cursor");
      }
      if (static_cast<std::uint64_t>(next_tx->lt_) >= static_cast<std::uint64_t>(current_lt)) {
        return td::Status::Error("getTransactions pagination cursor did not advance");
      }
    }
    for (auto& tx : local->transactions_) {
      if (tx->transaction_id_->lt_ <= to_transaction_lt) {
        reach_lt = true;
        break;
      }
      ++tx_count;
    }

    // it seems that previous_transaction_id_ is always not nullptr however, I'll leave it as it was in a Python version
    if (auto& next_tx = local->previous_transaction_id_; next_tx) {
      current_lt = next_tx->lt_;
      current_hash = next_tx->hash_;
    } else {
      reach_lt = true;
    }
    if (current_lt == 0) {
      reach_lt = true;
    }
    std::copy(
      std::move_iterator(local->transactions_.begin()),
      std::move_iterator(local->transactions_.end()),
      std::back_inserter(txs->transactions_)
    );
    if (local->previous_transaction_id_) {
      txs->previous_transaction_id_ = std::move(local->previous_transaction_id_);
    }
  }
  if (txs->transactions_.size() > tx_count) {
    txs->transactions_.resize(tx_count);
  }
  return std::move(txs);
}
td::Result<tonlib_api::raw_getTransactionsV2::ReturnType> TonlibWorker::tryLocateTransactionByIncomingMessage(
  const std::string& source, const std::string& destination, std::int64_t created_lt, multiclient::SessionPtr session
) const {
  if (!session || !session->is_valid()) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = std::nullopt};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, std::move(session)), "failed to get session: ");
  }
  return locate::FindTransaction(*this, session, locate::Direction::Incoming, source, destination, created_lt);
}

td::Result<tonlib_api::raw_getTransactionsV2::ReturnType> TonlibWorker::tryLocateTransactionByOutgoingMessage(
  const std::string& source, const std::string& destination, std::int64_t created_lt, multiclient::SessionPtr session
) const {
  if (!session || !session->is_valid()) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = std::nullopt};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, std::move(session)), "failed to get session: ");
  }
  return locate::FindTransaction(*this, session, locate::Direction::Outgoing, source, destination, created_lt);
}
}  // namespace ton_http::core
