#include "block_lookup.h"

#include "ton/ton-types.h"
#include "userver/utils/async.hpp"

namespace ton_http::core {

BlockLookup::BlockLookup(Lookup lookup) : lookup_(std::move(lookup)) {
  cache_.SetMaxLifetime(std::chrono::seconds{300});
}

td::Result<BlockLookup::Id> BlockLookup::resolve(
  std::int32_t workchain,
  std::int64_t shard,
  std::int32_t seqno,
  const std::string& root_hash,
  const std::string& file_hash,
  multiclient::SessionPtr session
) const {
  using namespace ton::tonlib_api;
  if (!root_hash.empty() && !file_hash.empty()) {
    return make_object<ton_blockIdExt>(workchain, shard, seqno, root_hash, file_hash);
  }

  const Key key{workchain, shard, seqno};
  if (auto hashes = cache_.GetOptionalNoUpdate(key)) {
    return make_object<ton_blockIdExt>(workchain, shard, seqno, std::move(hashes->first), std::move(hashes->second));
  }

  TRY_RESULT(id, lookup_(workchain, shard, seqno, std::move(session)));
  if (!id) {
    return td::Status::Error("lookupBlock returned no block ID");
  }
  // Only remember complete, exact matches returned by Tonlib. Caller-supplied hashes bypass the cache.
  if (id->workchain_ == workchain && id->shard_ == shard && id->seqno_ == seqno && id->root_hash_.size() == 32 &&
      id->file_hash_.size() == 32) {
    cache_.Put(key, Hashes{id->root_hash_, id->file_hash_});
  }
  return std::move(id);
}

td::Result<BlockLookup::ProofBlocks> BlockLookup::proofBlocks(
  std::int32_t workchain,
  std::int64_t shard,
  std::int32_t seqno,
  std::optional<std::int32_t> from_seqno,
  const multiclient::SessionPtr& session
) const {
  if (!from_seqno) {
    TRY_RESULT(target, lookup_(workchain, shard, seqno, session));
    return ProofBlocks{std::move(target), nullptr};
  }
  if (!session || !session->is_valid()) {
    return td::Status::Error("Parallel proof lookups require a selected server");
  }

  // Start on the same server, but let each archival retry select its own worker.
  auto target_session = std::make_shared<multiclient::Session>(*session);
  auto from_session = std::make_shared<multiclient::Session>(*session);
  auto from_task = userver::utils::Async("lookup_from_block", [this, from_session, seqno = *from_seqno] {
    return lookup_(ton::masterchainId, static_cast<std::int64_t>(ton::shardIdAll), seqno, from_session);
  });
  auto target_result = lookup_(workchain, shard, seqno, target_session);
  auto from_result = from_task.Get();

  // Keep the original session (including its start time) for the proof and HTTP metadata.
  // Prefer a server that could resolve the historical block if either lookup had to retry.
  const auto& selected = target_result.is_ok() && from_session->active_workers() != session->active_workers() ?
    from_session :
    target_session;
  if (selected->active_workers() != session->active_workers()) {
    auto workers = selected->active_workers();
    session->set_active_workers(std::move(workers));
  }
  TRY_RESULT(target, std::move(target_result));
  TRY_RESULT_PREFIX(from, std::move(from_result), "lookup from block error: ");
  return ProofBlocks{std::move(target), std::move(from)};
}

ton::tonlib_api::object_ptr<ton::tonlib_api::blocks_getShardBlockProof> BlockLookup::ProofBlocks::makeRequest() const {
  using namespace ton::tonlib_api;
  const auto copy_id = [](const Id& id) {
    return make_object<ton_blockIdExt>(id->workchain_, id->shard_, id->seqno_, id->root_hash_, id->file_hash_);
  };
  return make_object<blocks_getShardBlockProof>(copy_id(target), from ? 1 : 0, from ? copy_id(from) : nullptr);
}

}  // namespace ton_http::core
