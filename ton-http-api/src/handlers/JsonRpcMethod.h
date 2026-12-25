#pragma once

#include <string>
#include <string_view>

#include "userver/engine/deadline.hpp"
#include "userver/formats/json.hpp"
#include "userver/server/handlers/http_handler_base.hpp"
#include "userver/server/http/http_request.hpp"
#include "userver/server/request/request_context.hpp"

namespace ton_http::handlers {

// Keep the envelope outside the typed request: REST and RPC must use the same
// validation, cache key and serialized result, even when their ids differ.
struct JsonRpcCall {
  userver::formats::json::Value params;
  userver::formats::json::Value id;
  std::string method_path;
  userver::engine::Deadline deadline;
};

class JsonRpcMethod : public userver::server::handlers::HttpHandlerBase {
public:
  using HttpHandlerBase::HttpHandlerBase;
  using HttpRequest = userver::server::http::HttpRequest;
  using RequestContext = userver::server::request::RequestContext;

  static constexpr std::string_view kRpcCall{"json-rpc-call"};

  std::string HandleRequestThrow(const HttpRequest& request, RequestContext& context) const override = 0;

protected:
  static const JsonRpcCall* GetRpcCall(RequestContext& context) {
    return context.GetDataOptional<JsonRpcCall>(kRpcCall);
  }

  static userver::formats::json::Value GetPostParams(const HttpRequest& request, RequestContext& context) {
    if (const auto* rpc = GetRpcCall(context)) {
      return rpc->params;
    }
    return userver::formats::json::FromString(request.RequestBody());
  }
};

}  // namespace ton_http::handlers
