#include "converters/transactions.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "handlers/SerializedResult.h"
#include "td/utils/tests.h"
#include "vm/cells/CellBuilder.h"

namespace {
namespace api = ton::tonlib_api;
namespace json = userver::formats::json;
namespace schemas = ton_http::schemas::v2;
using ton_http::converters::Convert;
using ton_http::handlers::SerializedResult;

const std::string kFriendly = "EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9c";
const std::string kRaw = "0:" + std::string(64, '0');
const std::string kOther = "-1:" + std::string(64, '1');
const std::string kHash(32, 'h');
// Large enough to distinguish a transferred buffer from a copy, including embedded nulls.
const std::string kData = std::string(1024, '\xff') + std::string(1024, '\0');

api::object_ptr<api::raw_transaction> Transaction(const std::string& address, std::int64_t lt) {
  auto tx = api::make_object<api::raw_transaction>();
  tx->address_ = api::make_object<api::accountAddress>(address);
  tx->transaction_id_ = api::make_object<api::internal_transactionId>(lt, kHash);
  tx->utime_ = 100;
  tx->data_ = kData;
  tx->fee_ = 3;
  tx->storage_fee_ = 1;
  tx->other_fee_ = 2;
  return tx;
}

api::object_ptr<api::raw_message> Message(api::object_ptr<api::msg_Data> data) {
  auto msg = api::make_object<api::raw_message>();
  msg->source_ = api::make_object<api::accountAddress>(kFriendly);
  msg->destination_ = api::make_object<api::accountAddress>(kOther);
  msg->hash_ = msg->body_hash_ = kHash;
  msg->value_ = 100;
  msg->fwd_fee_ = msg->ihr_fee_ = 0;
  msg->created_lt_ = 10;
  msg->msg_data_ = std::move(data);
  for (int id : {7, 2, 9}) {
    msg->extra_currencies_.push_back(api::make_object<api::extraCurrency>(id, 100 * id));
  }
  return msg;
}

template <typename T>
void CheckReserved(const std::vector<T>& items, std::size_t count) {
  std::vector<T> reserved;
  reserved.reserve(count);
  ASSERT_EQ(items.size(), count);
  ASSERT_EQ(items.capacity(), reserved.capacity());
}

std::string Decode(const json::Value& value) {
  return td::base64_decode(value.As<std::string>()).move_as_ok();
}

TEST(TransactionConversion, MessageDataAndLegacyDecoding) {
  auto tx = Transaction(kFriendly, 20);
  auto raw = api::make_object<api::msg_dataRaw>();
  const auto body = vm::std_boc_serialize(vm::CellBuilder().store_long(65, 8).finalize()).move_as_ok();
  raw->body_ = body.as_slice().str();
  raw->init_state_ = kData;
  tx->in_msg_ = Message(std::move(raw));
  const std::string text(512, 'a');
  tx->out_msgs_.push_back(Message(api::make_object<api::msg_dataText>(text)));
  tx->out_msgs_.push_back(Message(api::make_object<api::msg_dataDecryptedText>(text + "b")));
  tx->out_msgs_.push_back(Message(api::make_object<api::msg_dataEncryptedText>(text + "c")));

  const auto standard = Convert<schemas::TransactionStd>(tx);
  const auto* storage = tx->data_.data();
  const auto legacy = Convert<schemas::Transaction>(std::move(tx));
  ASSERT_TRUE(legacy.data.GetUnderlying().data() == storage);
  CheckReserved(legacy.out_msgs, 3);
  CheckReserved(standard.out_msgs, 3);
  const auto ext = json::ValueBuilder{legacy}.ExtractValue();
  const auto std_tx = json::ValueBuilder{standard}.ExtractValue();
  const auto in = ext["in_msg"];
  ASSERT_EQ(in["msg_data"]["@type"].As<std::string>(), "msg.dataRaw");
  ASSERT_EQ(Decode(in["msg_data"]["body"]), body.as_slice().str());
  ASSERT_EQ(Decode(in["msg_data"]["init_state"]), kData);
  ASSERT_EQ(in["message"].As<std::string>(), "QQ==\n");
  ASSERT_EQ(ToString(in["msg_data"]), ToString(std_tx["in_msg"]["msg_data"]));

  const std::vector<std::string> types{"msg.dataText", "msg.dataDecryptedText", "msg.dataEncryptedText"};
  const std::vector<std::string> texts{text, text + "b", text + "c"};
  for (std::size_t i = 0; i < types.size(); ++i) {
    const auto out = ext["out_msgs"][i];
    ASSERT_EQ(out["msg_data"]["@type"].As<std::string>(), types[i]);
    ASSERT_EQ(Decode(out["msg_data"]["text"]), texts[i]);
    ASSERT_EQ(out["message"].As<std::string>(), texts[i]);
    ASSERT_EQ(ToString(out["msg_data"]), ToString(std_tx["out_msgs"][i]["msg_data"]));
    const auto& currencies = legacy.out_msgs[i].extra_currencies;
    CheckReserved(currencies, 3);
    ASSERT_EQ(currencies[0].id, 7);
    ASSERT_EQ(currencies[1].id, 2);
    ASSERT_EQ(currencies[2].id, 9);
  }
}

TEST(TransactionConversion, MixedHistoryAndRepeatedReads) {
  auto page = api::make_object<api::raw_transactions>();
  const std::vector<std::string> addresses{kFriendly, kFriendly, kOther, kRaw};
  const std::vector<std::string> accounts{kRaw, kRaw, kOther, kRaw};
  for (std::size_t i = 0; i < addresses.size(); ++i) {
    page->transactions_.push_back(Transaction(addresses[i], 20 - i));
  }
  page->transactions_.front()->in_msg_ = Message(api::make_object<api::msg_dataText>("comment"));
  const auto* storage = page->transactions_[0]->data_.data();
  const auto borrowed = Convert<schemas::Transactions>(page);
  ASSERT_EQ(page->transactions_[0]->data_, kData);
  ASSERT_TRUE(borrowed[0].data.GetUnderlying().data() != storage);
  const auto owned = Convert<schemas::Transactions>(std::move(page));
  ASSERT_TRUE(owned[0].data.GetUnderlying().data() == storage);
  const SerializedResult serialized{owned};
  const auto first = json::FromString(serialized.MakeSuccessBody("first"))["result"];
  const auto cached = json::FromString(serialized.MakeSuccessBody("second:c"))["result"];
  ASSERT_EQ(ToString(first), ToString(cached));
  ASSERT_EQ(ToString(first), ToString(json::ValueBuilder{borrowed}.ExtractValue()));
  ASSERT_EQ(first.GetSize(), addresses.size());
  ASSERT_EQ(cached[0]["in_msg"]["message"].As<std::string>(), "comment");
  for (std::size_t i = 0; i < addresses.size(); ++i) {
    ASSERT_EQ(first[i]["@type"].As<std::string>(), "ext.transaction");
    ASSERT_EQ(first[i]["address"]["account_address"].As<std::string>(), addresses[i]);
    ASSERT_EQ(first[i]["account"].As<std::string>(), accounts[i]);
    ASSERT_EQ(first[i]["transaction_id"]["lt"].As<std::string>(), std::to_string(20 - i));
    ASSERT_EQ(Decode(first[i]["data"]), kData);
  }
}

TEST(TransactionConversion, AccountPageSizesAndCursor) {
  for (std::size_t count : {0, 3, 1000}) {
    auto page = api::make_object<api::raw_transactions>();
    page->previous_transaction_id_ = api::make_object<api::internal_transactionId>(10, kHash);
    for (std::size_t i = 0; i < count; ++i) {
      page->transactions_.push_back(Transaction(kFriendly, 10 + count - i));
    }
    const auto legacy = Convert<schemas::Transactions>(page);
    CheckReserved(legacy, count);
    for (const auto& tx : legacy) {
      ASSERT_EQ(tx.account.GetUnderlying(), kRaw);
    }
    const auto* storage = count ? page->transactions_.front()->data_.data() : nullptr;
    const auto standard = Convert<schemas::TransactionsStd>(std::move(page));
    CheckReserved(standard.transactions, count);
    ASSERT_EQ(standard.previous_transaction_id.lt, 10);
    if (count) {
      ASSERT_TRUE(standard.transactions[0].data.GetUnderlying().data() == storage);
      ASSERT_EQ(standard.transactions.back().transaction_id.lt, 11);
    }
  }
}

TEST(TransactionConversion, ShortAndExtendedBlockPages) {
  auto block = api::make_object<api::blocks_transactions>();
  block->id_ = api::make_object<api::ton_blockIdExt>(-1, 0, 100, kHash, kHash);
  block->req_count_ = 100;
  block->incomplete_ = false;
  auto extended = api::make_object<api::blocks_transactionsExt>();
  extended->id_ = api::make_object<api::ton_blockIdExt>(-1, 0, 100, kHash, kHash);
  extended->req_count_ = 100;
  extended->incomplete_ = false;
  for (int i : {1, 1, 2}) {
    auto id = api::make_object<api::blocks_shortTxId>();
    id->mode_ = 7;
    id->lt_ = 10 + block->transactions_.size();
    id->account_ = std::string(32, static_cast<char>(i * 17));
    id->hash_ = kHash;
    extended->transactions_.push_back(Transaction("-1:" + std::string(64, '0' + i), id->lt_));
    block->transactions_.push_back(std::move(id));
  }
  const auto compact = Convert(block);
  const auto* storage = extended->transactions_[0]->data_.data();
  const auto full = Convert(std::move(extended));
  CheckReserved(compact.transactions, 3);
  CheckReserved(full.transactions, 3);
  ASSERT_EQ(full.req_count, 100);
  ASSERT_TRUE(full.transactions[0].data.GetUnderlying().data() == storage);
  const auto rows = json::ValueBuilder{full}.ExtractValue()["transactions"];
  for (std::size_t i = 0; i < compact.transactions.size(); ++i) {
    const auto single = Convert(block->transactions_[i], -1);
    ASSERT_EQ(single.account.GetUnderlying(), compact.transactions[i].account.GetUnderlying());
    ASSERT_EQ(rows[i]["account"].As<std::string>(), compact.transactions[i].account.GetUnderlying());
    ASSERT_EQ(Decode(rows[i]["data"]), kData);
    ASSERT_EQ(full.transactions[i].transaction_id.lt, compact.transactions[i].lt);
  }
}

TEST(TransactionConversion, ShardCellOwnership) {
  auto cell = api::make_object<api::tvm_cell>(kData);
  const auto* storage = cell->bytes_.data();
  const auto borrowed = Convert(cell);
  ASSERT_EQ(cell->bytes_, kData);
  ASSERT_TRUE(borrowed.bytes.GetUnderlying().data() != storage);
  const auto owned = Convert(std::move(cell));
  ASSERT_TRUE(owned.bytes.GetUnderlying().data() == storage);
  ASSERT_EQ(Decode(json::ValueBuilder{owned}.ExtractValue()["bytes"]), kData);
}
}  // namespace

int main() {
  auto& runner = td::TestsRunner::get_default();
  runner.run_all();
  return runner.any_test_failed() ? 1 : 0;
}
