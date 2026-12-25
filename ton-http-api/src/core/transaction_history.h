#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "auto/tl/tonlib_api.h"
#include "td/utils/Status.h"

namespace ton_http::core::history {

inline constexpr std::size_t kPageSize = 256;

struct PageRequest {
  const ton::tonlib_api::internal_transactionId& cursor;
  std::size_t count;
  std::optional<bool> archival;

  bool retry_archival() const {
    return !archival.has_value();
  }
};

template <typename GetState, typename GetPage>
td::Result<ton::tonlib_api::raw_getTransactionsV2::ReturnType> read(
  std::optional<std::int64_t> from_lt,
  std::string from_hash,
  std::int64_t to_lt,
  std::size_t count,
  std::size_t chunk_size,
  std::optional<bool> archival,
  GetState get_state,
  GetPage get_page
) {
  namespace api = ton::tonlib_api;
  if (chunk_size == 0) {
    return td::Status::Error("getTransactions chunk size must be positive");
  }

  auto result = api::make_object<api::raw_transactions>();
  auto& cursor = result->previous_transaction_id_;
  bool verify_cursor = from_lt.has_value() && !from_hash.empty();
  if (verify_cursor) {
    cursor = api::make_object<api::internal_transactionId>(*from_lt, std::move(from_hash));
  } else {
    TRY_RESULT(state, get_state());
    cursor = std::move(state->last_transaction_id_);
  }

  while (cursor && result->transactions_.size() < count) {
    // Only tonlib's cursors can stop a read early. A caller-supplied pair must reach tonlib first.
    if (!verify_cursor && (cursor->lt_ == 0 || cursor->lt_ <= to_lt)) {
      break;
    }
    const auto limit = std::min(chunk_size, count - result->transactions_.size());
    TRY_RESULT(page, get_page(PageRequest{*cursor, limit, archival}));
    verify_cursor = false;
    if (page->transactions_.size() > limit) {
      return td::Status::Error("getTransactions returned more transactions than requested");
    }
    if (const auto& next = page->previous_transaction_id_; next && next->lt_ != 0) {
      if (page->transactions_.empty()) {
        return td::Status::Error("getTransactions returned an empty page with a continuation cursor");
      }
      if (static_cast<std::uint64_t>(next->lt_) >= static_cast<std::uint64_t>(cursor->lt_)) {
        return td::Status::Error("getTransactions pagination cursor did not advance");
      }
    }
    for (auto& tx : page->transactions_) {
      if (tx->transaction_id_->lt_ <= to_lt) {
        // The next read is inclusive, so resume at the first transaction we did not return.
        cursor = std::move(tx->transaction_id_);
        return std::move(result);
      }
      result->transactions_.push_back(std::move(tx));
    }
    cursor = std::move(page->previous_transaction_id_);
  }
  // Std requires an ID even if tonlib omits the terminal cursor.
  if (!cursor) {
    cursor = api::make_object<api::internal_transactionId>(0, std::string(32, '\0'));
  }
  return std::move(result);
}

}  // namespace ton_http::core::history
