#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "JsonRpcMethod.h"
#include "RequestTiming.h"
#include "userver/logging/fwd.hpp"
#include "userver/logging/level.hpp"
#include "userver/utils/function_ref.hpp"

namespace multiclient {
class Session;
}

namespace ton_http::core {
class TonlibComponent;
}

namespace ton_http::utils {
class TonlibException;
}

namespace ton_http::handlers {

class SerializedResult;

class TonlibHandlerBase : public JsonRpcMethod {
public:
  static constexpr std::string_view kTiming{"request-timing"};
  static constexpr std::string_view kSession{"session"};
  static constexpr std::string_view kRequest{"request"};

  explicit TonlibHandlerBase(
    const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
  );

  void LogMalformedRequest(const HttpRequest& request, RequestContext&) const;
  static userver::yaml_config::Schema GetStaticConfigSchema();

protected:
  std::shared_ptr<multiclient::Session> CreateSession(RequestContext& context) const;

  std::string MakeErrorResponse(
    const HttpRequest& request, RequestContext& context, const utils::TonlibException& exc
  ) const;
  std::string MakeSuccessResponse(
    const HttpRequest& request, RequestContext& context, const SerializedResult& result, bool is_cached
  ) const;
  void LogJsonResponse(
    const HttpRequest& request,
    RequestContext& context,
    userver::utils::function_ref<userver::formats::json::Value()> make_parsed_request,
    std::string_view response,
    userver::logging::Level level
  ) const;

  core::TonlibComponent& tonlib_component_;
  userver::logging::LoggerPtr logger_;

private:
  static std::string MakeExtra(RequestContext& context, bool cached);
  bool use_custom_serializer_;
};

}  // namespace ton_http::handlers
