#pragma once
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "auto/tl/tonlib_api.h"
#include "block/block.h"
#include "common.hpp"
#include "schemas/v2.hpp"
#include "td/utils/base64.h"
#include "td/utils/misc.h"
#include "vm/boc.h"

namespace ton_http::converters {

using namespace ton;

inline schemas::v2::ShortTxId Convert(
  const tonlib_api::object_ptr<tonlib_api::blocks_shortTxId>& value, const std::string& workchain_prefix
) {
  schemas::v2::ShortTxId result;
  result.mode = value->mode_;
  result.account = types::ton_addr{workchain_prefix + td::hex_encode(value->account_)};
  result.lt = value->lt_;
  result.hash = types::ton_hash{value->hash_};
  return result;
}

inline schemas::v2::ShortTxId Convert(
  const tonlib_api::object_ptr<tonlib_api::blocks_shortTxId>& value, std::int32_t workchain
) {
  return Convert(value, std::to_string(workchain) + ":");
}

inline schemas::v2::BlockTransactions Convert(const tonlib_api::blocks_getTransactions::ReturnType& value) {
  schemas::v2::BlockTransactions result;
  result.id = Convert(value->id_);
  result.req_count = value->req_count_;
  result.incomplete = value->incomplete_;
  result.transactions.reserve(value->transactions_.size());
  const auto workchain_prefix = std::to_string(result.id.workchain) + ":";
  for (const auto& item : value->transactions_) {
    result.transactions.emplace_back(Convert(item, workchain_prefix));
  }
  return result;
}

template <typename To>
To Convert(const tonlib_api::object_ptr<tonlib_api::raw_message>&) {
  throw std::logic_error("Not implemented");
}

inline schemas::v2::MsgData Convert(const tonlib_api::object_ptr<tonlib_api::msg_Data>& value) {
  schemas::v2::MsgData result;
  ton::tonlib_api::downcast_call(
    *value.get(),
    td::overloaded(
      [&](const tonlib_api::msg_dataRaw& val) {
        schemas::v2::MsgDataRaw res;
        res.body = types::bytes{val.body_};
        res.init_state = types::bytes{val.init_state_};
        result = std::move(res);
      },
      [&](const tonlib_api::msg_dataText& val) {
        schemas::v2::MsgDataText res;
        res.text = types::bytes{val.text_};
        result = std::move(res);
      },
      [&](const tonlib_api::msg_dataDecryptedText& val) {
        schemas::v2::MsgDataDecryptedText res;
        res.text = types::bytes{val.text_};
        result = std::move(res);
      },
      [&](const tonlib_api::msg_dataEncryptedText& val) {
        schemas::v2::MsgDataEncryptedText res;
        res.text = types::bytes{val.text_};
        result = std::move(res);
      },
      [&](const auto&) { LOG_ERROR() << "Unsupported msg data type: " << value->get_id(); }
    )
  );
  return result;
}


template <>
inline schemas::v2::MessageStd Convert<schemas::v2::MessageStd>(
  const tonlib_api::object_ptr<tonlib_api::raw_message>& value
) {
  schemas::v2::MessageStd result;
  result.hash = types::ton_hash{value->hash_};
  result.source = Convert(value->source_);
  result.destination = Convert(value->destination_);
  result.value = types::int256{std::to_string(value->value_)};
  result.extra_currencies = Convert(value->extra_currencies_);
  result.fwd_fee = types::int256{std::to_string(value->fwd_fee_)};
  result.ihr_fee = types::int256{std::to_string(value->ihr_fee_)};
  result.created_lt = value->created_lt_;
  result.body_hash = types::ton_hash{value->body_hash_};
  if (value->msg_data_) {
    result.msg_data = Convert(value->msg_data_);
  }
  return result;
}

template <>
inline schemas::v2::Message Convert<schemas::v2::Message>(
  const tonlib_api::object_ptr<tonlib_api::raw_message>& value
) {
  schemas::v2::Message result;
  result.hash = types::ton_hash{value->hash_};
  result.source = types::ton_addr{value->source_->account_address_};
  result.destination = types::ton_addr{value->destination_->account_address_};
  result.value = types::int256{std::to_string(value->value_)};
  result.extra_currencies = Convert(value->extra_currencies_);
  result.fwd_fee = types::int256{std::to_string(value->fwd_fee_)};
  result.ihr_fee = types::int256{std::to_string(value->ihr_fee_)};
  result.created_lt = value->created_lt_;
  result.body_hash = types::ton_hash{value->body_hash_};
  if (value->msg_data_) {
    result.msg_data = Convert(value->msg_data_);
    tonlib_api::downcast_call(
      *value->msg_data_,
      td::overloaded(
        [&](const tonlib_api::msg_dataRaw& data) {
          auto r_body_cell = vm::std_boc_deserialize(data.body_);
          if (r_body_cell.is_ok()) {
            auto body_cell = r_body_cell.move_as_ok();
            auto r_loaded_cell = body_cell->load_cell();
            if (r_loaded_cell.is_ok()) {
              auto loaded_cell = r_loaded_cell.move_as_ok();
              const size_t n_bytes = (loaded_cell.data_cell->get_bits() + 7) / 8;
              const size_t n_trailing_bits = (8 - loaded_cell.data_cell->get_bits() % 8) % 8;
              std::string buffer(n_bytes, 0);
              if (!buffer.empty()) {
                std::memcpy(buffer.data(), loaded_cell.data_cell->get_data(), n_bytes);
                if (n_trailing_bits != 0) {
                  // This zeroes the trailing bits which are 1 in C++ and 0 in the Python implementation.
                  buffer.back() =
                    static_cast<char>(buffer.back() & ~static_cast<char>((1 << n_trailing_bits) - 1));
                }
              }
              result.message = td::base64_encode(buffer) + (!buffer.empty() ? "\n" : ""); // this is back compatibility
            } else {
              result.message_decode_error = "Failed to load cell or get body slice. But why?";
              LOG_ERROR() << "Failed to load cell or get body slice. But why? msg_hash: " << value->hash_;
            }
          } else {
            result.message_decode_error = "Failed to load cell or get body slice. But why?";
            LOG_ERROR() << "Failed to load cell or get body slice. But why? msg_hash: " << value->hash_;
          }
        },
        [&](const tonlib_api::msg_dataText& data) { result.message = data.text_; },
        [&](const tonlib_api::msg_dataDecryptedText& data) { result.message = data.text_; },
        [&](const tonlib_api::msg_dataEncryptedText& data) { result.message = data.text_; },
        [&](const auto& x) { LOG_DEBUG() << "failed to decode type " << x.get_id(); }
      )
    );
  }
  return result;
}

namespace detail {

template <typename To, typename Transaction>
To ConvertTransaction(Transaction&& value, const To* previous = nullptr) {
  To result;
  result.address = Convert(value.address_);
  if constexpr (!std::is_same_v<To, schemas::v2::TransactionStd>) {
    // Account histories usually repeat one address; blocks may switch accounts between rows.
    if (previous && previous->address.account_address.GetUnderlying() == value.address_->account_address_) {
      result.account = previous->account;
    } else {
      const auto account = block::StdAddress::parse(value.address_->account_address_).move_as_ok();
      result.account = types::ton_addr{std::to_string(account.workchain) + ":" + account.addr.to_hex()};
    }
  }
  result.utime = value.utime_;
  result.transaction_id = Convert(value.transaction_id_);
  result.fee = types::int256{std::to_string(value.fee_)};
  result.storage_fee = types::int256{std::to_string(value.storage_fee_)};
  result.other_fee = types::int256{std::to_string(value.other_fee_)};
  using Message = typename decltype(result.out_msgs)::value_type;
  if (value.in_msg_) {
    result.in_msg = Convert<Message>(value.in_msg_);
  }
  result.out_msgs.reserve(value.out_msgs_.size());
  for (const auto& msg : value.out_msgs_) {
    result.out_msgs.emplace_back(Convert<Message>(msg));
  }
  result.data = types::bytes{std::forward<Transaction>(value).data_};
  return result;
}

template <typename To, typename Page>
std::vector<To> ConvertTransactionList(Page&& page) {
  std::vector<To> result;
  result.reserve(page.transactions_.size());
  for (auto& tx : page.transactions_) {
    const auto* previous = result.empty() ? nullptr : &result.back();
    // Dereferencing an object_ptr always yields an lvalue. Only an owned page can give up its BoCs.
    if constexpr (std::is_lvalue_reference_v<Page>) {
      result.emplace_back(ConvertTransaction<To>(*tx, previous));
    } else {
      result.emplace_back(ConvertTransaction<To>(std::move(*tx), previous));
    }
  }
  return result;
}

template <typename To, typename Page>
To ConvertTransactionPage(Page&& page) {
  if constexpr (std::is_same_v<To, schemas::v2::Transactions>) {
    return ConvertTransactionList<schemas::v2::Transaction>(std::forward<Page>(page));
  } else {
    To result;
    if constexpr (std::is_same_v<To, schemas::v2::TransactionsStd>) {
      result.previous_transaction_id = Convert(page.previous_transaction_id_);
    } else {
      result.id = Convert(page.id_);
      result.req_count = page.req_count_;
      result.incomplete = page.incomplete_;
    }
    using Transaction = typename decltype(result.transactions)::value_type;
    result.transactions = ConvertTransactionList<Transaction>(std::forward<Page>(page));
    return result;
  }
}

}  // namespace detail

template <typename To>
To Convert(const tonlib_api::object_ptr<tonlib_api::raw_transaction>& value) {
  return detail::ConvertTransaction<To>(*value);
}

template <typename To>
To Convert(tonlib_api::object_ptr<tonlib_api::raw_transaction>&& value) {
  return detail::ConvertTransaction<To>(std::move(*value));
}

inline schemas::v2::BlockTransactionsExt Convert(const tonlib_api::blocks_getTransactionsExt::ReturnType& value) {
  return detail::ConvertTransactionPage<schemas::v2::BlockTransactionsExt>(*value);
}

inline schemas::v2::BlockTransactionsExt Convert(tonlib_api::blocks_getTransactionsExt::ReturnType&& value) {
  return detail::ConvertTransactionPage<schemas::v2::BlockTransactionsExt>(std::move(*value));
}

template <typename To>
To Convert(const tonlib_api::object_ptr<tonlib_api::raw_transactions>& value) {
  return detail::ConvertTransactionPage<To>(*value);
}

template <typename To>
To Convert(tonlib_api::object_ptr<tonlib_api::raw_transactions>&& value) {
  return detail::ConvertTransactionPage<To>(std::move(*value));
}

}  // namespace ton_http::converters
