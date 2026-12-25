#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <stdexcept>

#include "handlers/RequestCache.h"
#include "handlers/SerializedResult.h"
#include "schemas/v2.hpp"

namespace ton_http::handlers {

// Each handler belongs to one TonlibComponent (one network) and owns its own serialized pages.
class TransactionHistoryCache {
public:
  using Request = schemas::v2::TransactionsRequest;
  using Cache = RequestCache<Request, SerializedResultPtr>;

  TransactionHistoryCache(
    const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
  ) {
    const auto size = config["history_cache_size"].As<std::size_t>(0);
    if (!size || !config["cache_enabled"].As<bool>(false)) {
      return;
    }
    const auto ttl = config["history_cache_ttl"].As<std::chrono::milliseconds>();
    if (ttl.count() <= 0) {
      throw std::runtime_error("history_cache_ttl must be positive when the history cache is enabled");
    }
    if (size < config["cache_ways"].As<std::size_t>(16)) {
      throw std::runtime_error("history_cache_size must be at least cache_ways");
    }
    pages_.emplace(config, context, size, ttl, "-history");
  }

  const Cache& Select(const Request& request, const Cache& latest) const {
    return UseHistory(request) ? *pages_ : latest;
  }

  template <typename Transactions>
  bool IsCacheable(const Request& request, const Transactions& transactions) const {
    if (!UseHistory(request)) {
      return true;
    }
    // Keep an empty or unconfirmed reply out of the longer-lived cache.
    if (transactions.empty()) {
      return false;
    }
    const auto& id = transactions.front().transaction_id;
    return id.lt == *request.lt && id.hash == *request.hash;
  }

  bool IsCacheable(const Request& request, const schemas::v2::TransactionsStd& response) const {
    return IsCacheable(request, response.transactions);
  }

private:
  bool UseHistory(const Request& request) const {
    return pages_ && request.lt.value_or(0) > 0 && request.hash && !request.hash->empty();
  }

  std::optional<Cache> pages_;
};

}  // namespace ton_http::handlers
