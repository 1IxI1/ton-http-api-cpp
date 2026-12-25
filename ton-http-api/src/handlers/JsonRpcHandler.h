#pragma once

#include <unordered_map>

#include "JsonRpcMethod.h"
#include "userver/components/component_config.hpp"
#include "userver/components/component_context.hpp"
#include "userver/logging/component.hpp"
#include "userver/yaml_config/merge_schemas.hpp"

namespace ton_http::handlers {

class JsonRpcHandler : public userver::server::handlers::HttpHandlerBase {
public:
  using HttpHandlerBase::HttpHandlerBase;
  using HttpRequest = userver::server::http::HttpRequest;
  using RequestContext = userver::server::request::RequestContext;

  static constexpr std::string_view kName = "handler-JsonRpc";

  JsonRpcHandler(
    const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
  );
  ~JsonRpcHandler() override = default;

  std::string HandleRequestThrow(
    const HttpRequest& request, RequestContext& context
  ) const override;

  static userver::yaml_config::Schema GetStaticConfigSchema();

private:
  userver::logging::LoggerPtr logger_;
  std::unordered_map<std::string_view, const JsonRpcMethod*> methods_;
};

}  // namespace ton_http::handlers
