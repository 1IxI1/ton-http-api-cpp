#pragma once

#include <chrono>
#include <cstdint>
#include <ctime>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>

#include <boost/container_hash/hash.hpp>
#include <userver/cache/expirable_lru_cache.hpp>

#include "auto/tl/tonlib_api.h"
#include "td/utils/Status.h"
#include "tonlib-multiclient/session.h"

namespace ton_http::core {

// Each worker has a single network and owns its own block lookup cache.
class BlockLookup {
public:
  using Id = ton::tonlib_api::blocks_lookupBlock::ReturnType;
  using Lookup = std::function<td::Result<Id>(std::int32_t, std::int64_t, std::int32_t, multiclient::SessionPtr)>;
  struct ProofBlocks {
    Id target;
    Id from;

    ton::tonlib_api::object_ptr<ton::tonlib_api::blocks_getShardBlockProof> makeRequest() const;
  };

  explicit BlockLookup(Lookup lookup);

  td::Result<Id> resolve(
    std::int32_t workchain,
    std::int64_t shard,
    std::int32_t seqno,
    const std::string& root_hash,
    const std::string& file_hash,
    multiclient::SessionPtr session
  ) const;

  td::Result<ProofBlocks> proofBlocks(
    std::int32_t workchain,
    std::int64_t shard,
    std::int32_t seqno,
    std::optional<std::int32_t> from_seqno,
    const multiclient::SessionPtr& session
  ) const;

private:
  using Key = std::tuple<std::int32_t, std::int64_t, std::int32_t>;
  using Hashes = std::pair<std::string, std::string>;

  Lookup lookup_;
  mutable userver::cache::ExpirableLruCache<Key, Hashes, boost::hash<Key>> cache_{16, 64};
};

}  // namespace ton_http::core
