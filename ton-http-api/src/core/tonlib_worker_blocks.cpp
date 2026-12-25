#include "tonlib_worker.h"
#include "utils/common.hpp"

namespace ton_http::core {
td::Result<ConsensusBlockResult> TonlibWorker::getConsensusBlock(multiclient::SessionPtr) const {
  TRY_RESULT(res, tonlib_.get_consensus_block<userver::engine::Promise>());
  return ConsensusBlockResult{res, std::time(nullptr)};
}
td::Result<tonlib_api::blocks_getMasterchainInfo::ReturnType> TonlibWorker::getMasterchainInfo(
  multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getMasterchainInfo>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator = [] { return tonlib_api::make_object<tonlib_api::blocks_getMasterchainInfo>(); },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<tonlib_api::blocks_getMasterchainInfoExt::ReturnType> TonlibWorker::getMasterchainInfoExt(
  std::int32_t mode, multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getMasterchainInfoExt>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator = [mode] { return tonlib_api::make_object<tonlib_api::blocks_getMasterchainInfoExt>(mode); },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<tonlib_api::blocks_getMasterchainBlockSignatures::ReturnType> TonlibWorker::getMasterchainBlockSignatures(
  std::int32_t seqno, multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getMasterchainBlockSignatures>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator =
      [seqno] { return tonlib_api::make_object<tonlib_api::blocks_getMasterchainBlockSignatures>(seqno); },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<tonlib_api::blocks_lookupBlock::ReturnType> TonlibWorker::lookupBlock(
  const std::int32_t& workchain,
  const std::int64_t& shard,
  const std::optional<std::int32_t>& seqno,
  const std::optional<std::int64_t>& lt,
  const std::optional<std::int32_t>& unixtime,
  multiclient::SessionPtr session
) const {
  int lookupMode = 0;
  if (seqno.has_value()) {
    lookupMode += 1;
  }
  if (lt.has_value()) {
    lookupMode += 2;
  }
  if (unixtime.has_value()) {
    lookupMode += 4;
  }

  // try non-archival
  auto request = multiclient::RequestFunction<tonlib_api::blocks_lookupBlock>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator =
      [lookupMode, workchain, shard, seqno, lt, unixtime] {
        return tonlib_api::make_object<tonlib_api::blocks_lookupBlock>(
          lookupMode,
          tonlib_api::make_object<tonlib_api::ton_blockId>(workchain, shard, seqno.has_value() ? seqno.value() : 0),
          (lt.has_value() ? lt.value() : 0),
          (unixtime.has_value() ? unixtime.value() : 0)
        );
      },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<tonlib_api::blocks_getShardBlockProof::ReturnType> TonlibWorker::getShardBlockProof(
  const std::int32_t& workchain,
  const std::int64_t& shard,
  const std::int32_t& seqno,
  const std::optional<std::int32_t>& from_seqno,
  multiclient::SessionPtr session
) const {
  if (from_seqno && (!session || !session->is_valid())) {
    const auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single};
    TRY_RESULT_ASSIGN(session, get_session(options, std::move(session)));
  }
  TRY_RESULT(ids, block_lookup_.proofBlocks(workchain, shard, seqno, from_seqno, session));
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getShardBlockProof>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator =
      [blocks = std::make_shared<const BlockLookup::ProofBlocks>(std::move(ids))] { return blocks->makeRequest(); },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<tonlib_api::blocks_getShards::ReturnType> TonlibWorker::getShards(
  std::optional<std::int32_t> mc_seqno,
  std::optional<std::int64_t> lt,
  std::optional<std::int32_t> unixtime,
  multiclient::SessionPtr session
) const {
  TRY_RESULT(blk_id, lookupBlock(ton::masterchainId, ton::shardIdAll, mc_seqno, lt, unixtime, session));
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getShards>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator =
      [w = blk_id->workchain_,
       s = blk_id->shard_,
       ss = blk_id->seqno_,
       r = blk_id->root_hash_,
       f = blk_id->file_hash_] {
        return tonlib_api::make_object<tonlib_api::blocks_getShards>(
          tonlib_api::make_object<tonlib_api::ton_blockIdExt>(w, s, ss, r, f)
        );
      },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<tonlib_api::blocks_getBlockHeader::ReturnType> TonlibWorker::getBlockHeader(
  const std::int32_t& workchain,
  const std::int64_t& shard,
  const std::int32_t& seqno,
  const std::string& root_hash,
  const std::string& file_hash,
  multiclient::SessionPtr session
) const {
  TRY_RESULT(blk_id, block_lookup_.resolve(workchain, shard, seqno, root_hash, file_hash, session));
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getBlockHeader>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator =
      [w = blk_id->workchain_,
       s = blk_id->shard_,
       ss = blk_id->seqno_,
       r = blk_id->root_hash_,
       f = blk_id->file_hash_] {
        return tonlib_api::make_object<tonlib_api::blocks_getBlockHeader>(
          tonlib_api::make_object<tonlib_api::ton_blockIdExt>(w, s, ss, r, f)
        );
      },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<tonlib_api::blocks_getBlock::ReturnType> TonlibWorker::getBlock(
  const std::int32_t& workchain,
  const std::int64_t& shard,
  const std::int32_t& seqno,
  const std::string& root_hash,
  const std::string& file_hash,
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
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getBlock>{
    .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
    .request_creator =
      [w = blk_id->workchain_,
       s = blk_id->shard_,
       ss = blk_id->seqno_,
       r = blk_id->root_hash_,
       f = blk_id->file_hash_] {
        return tonlib_api::make_object<tonlib_api::blocks_getBlock>(
          tonlib_api::make_object<tonlib_api::ton_blockIdExt>(w, s, ss, r, f)
        );
      },
    .session = session
  };
  return send_request_function(std::move(request), !archival.has_value());
}
td::Result<tonlib_api::blocks_getOutMsgQueueSizes::ReturnType> TonlibWorker::getOutMsgQueueSizes(
  multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::blocks_getOutMsgQueueSizes>{
    .parameters = {.mode = multiclient::RequestMode::Single},
    .request_creator = [] { return tonlib_api::make_object<tonlib_api::blocks_getOutMsgQueueSizes>(); },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
}  // namespace ton_http::core
