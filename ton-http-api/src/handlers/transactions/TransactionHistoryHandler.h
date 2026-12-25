#pragma once

#include "TransactionHistoryCache.h"
#include "handlers/TonlibRequestHandler.h"

namespace ton_http::handlers {

template <typename Response>
class TransactionHistoryHandler : public TonlibRequestHandler<schemas::v2::TransactionsRequest, Response> {
  using Request = schemas::v2::TransactionsRequest;
  using Base = TonlibRequestHandler<Request, Response>;

public:
  TransactionHistoryHandler(
    const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
  ) :
      Base(config, context), history_(config, context) {
  }

  static userver::yaml_config::Schema GetStaticConfigSchema() {
    return userver::yaml_config::MergeSchemas<Base>(R"(
type: object
description: Account transaction history
additionalProperties: false
properties:
  history_cache_size:
    type: integer
    description: Maximum number of fixed-cursor pages (0 uses the regular cache)
    defaultDescription: 0
  history_cache_ttl:
    type: string
    description: Positive lifetime required when history_cache_size is enabled
)");
  }

private:
  const typename Base::ResponseCache& GetCache(const Request& request) const override {
    return history_.Select(request, Base::GetCache(request));
  }

  bool IsCacheable(const Request& request, const Response& response) const override {
    return history_.IsCacheable(request, response);
  }

  TransactionHistoryCache history_;
};

}  // namespace ton_http::handlers
