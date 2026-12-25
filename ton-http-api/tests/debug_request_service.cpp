#include <atomic>
#include <stdexcept>
#include <string>

#include "handlers/JsonRpcHandler.h"
#include "handlers/RequestCache.h"
#include "handlers/RequestTiming.h"
#include "handlers/SerializedResult.h"
#include "middleware/DebugRequestMiddleware.h"
#include "userver/cache/expirable_lru_cache.hpp"
#include "userver/components/minimal_server_component_list.hpp"
#include "userver/formats/json.hpp"
#include "userver/logging/component.hpp"
#include "userver/logging/json_string.hpp"
#include "userver/logging/log.hpp"
#include "userver/server/handlers/exceptions.hpp"
#include "userver/server/handlers/http_handler_base.hpp"
#include "userver/utils/daemon_run.hpp"

namespace {

// Exercises the real middleware and JSON-RPC handler without a TON node. This
// handler supplies a structured logging path, a cache, and exceptional responses.
class DebugRequestTestHandler final : public ton_http::handlers::JsonRpcMethod {
public:
  static constexpr std::string_view kName{"handler-debug-request-test"};

  DebugRequestTestHandler(
    const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
  ) :
      JsonRpcMethod(config, context),
      logger_(context.FindComponent<userver::components::Logging>().GetLogger("api-v2")),
      rpc_logger_(context.FindComponent<userver::components::Logging>().GetLogger("api-v2-jsonrpc")),
      results_(config, context) {
  }

  static userver::yaml_config::Schema GetStaticConfigSchema() {
    return userver::yaml_config::MergeSchemas<HttpHandlerBase>(R"(
type: object
description: Debug request test
additionalProperties: false
properties:
  cache_enabled:
    type: boolean
    description: Enable the masterchain info cache
)");
  }

private:
  std::string HandleRequestThrow(
    const userver::server::http::HttpRequest& request, userver::server::request::RequestContext& context
  ) const override {
    const auto& mode = request.GetArg("mode");
    if (mode == "flush") {
      userver::logging::LogFlush(*logger_);
      userver::logging::LogFlush(*rpc_logger_);
      return "{}";
    }
    if (mode == "throw") {
      throw std::runtime_error("debug request test exception");
    }
    if (mode == "nonstd-throw") {
      throw 1;
    }
    if (mode == "custom-error") {
      throw ClientError{ExternalBody{"test rejection"}};
    }

    const auto* rpc = GetRpcCall(context);
    const auto path = rpc ? rpc->method_path : request.GetRequestPath();
    if (path == "/api/v2/getMasterchainInfo") {
      return MasterchainInfo(request, context);
    }

    bool cache_hit = false;
    auto response = std::string{"{\"ok\":true}"};
    if (rpc) {
      response = ton_http::handlers::SerializedResult{GetPostParams(request, context)}.MakeSuccessBody("_", &rpc->id);
    }
    if (mode == "cached") {
      const auto& key = request.GetArg("cache_key");
      if (const auto cached = cache_.GetOptionalUnexpirable(key)) {
        response = *cached;
        cache_hit = true;
      } else {
        response = "{\"ok\":true,\"generation\":" + std::to_string(++generation_) + "}";
        cache_.Put(key, response);
      }
    }
    if (mode == "malformed") {
      request.GetHttpResponse().SetStatus(userver::server::http::HttpStatus::kUnprocessableEntity);
      response = "{\"ok\":false}";
    }
    if (mode == "fallback" || mode == "plain") {
      return mode == "plain" ? "plain text response" : response;
    }

    const auto make_log_extra = [&] {
      userver::logging::LogExtra extra;
      extra.Extend("http_method", request.GetMethodStr());
      extra.Extend("api_method", path);
      extra.Extend(
        "request",
        request.RequestBody().empty() ? userver::formats::json::MakeObject("id", request.GetArg("id")) :
                                        GetPostParams(request, context)
      );
      extra.Extend("response", userver::logging::JsonString{response});
      extra.Extend("cache_hit", cache_hit);
      return extra;
    };
    if (!ton_http::middleware::LogDebugRequest(context, *logger_, make_log_extra, rpc != nullptr)) {
      LOG_INFO_TO(*logger_) << make_log_extra();
    }
    return response;
  }

  std::string MasterchainInfo(const HttpRequest& request, RequestContext& context) const {
    using namespace ton_http::handlers;
    const RequestTiming timing;
    if (request.GetMethod() == userver::server::http::HttpMethod::kGet) {
      return ToString(userver::formats::json::MakeObject("posts", posts_.load(), "loads", generation_.load()));
    }
    const auto* rpc = GetRpcCall(context);
    if (!rpc) {
      ++posts_;
    }
    const auto params = GetPostParams(request, context);
    if (!params.IsObject() || !params.IsEmpty()) {
      request.GetHttpResponse().SetStatus(userver::server::http::HttpStatus::kUnprocessableEntity);
      return MakeErrorBody("expected empty params", 422, timing.Extra({}, false), rpc ? &rpc->id : nullptr);
    }
    const auto key = results_.PrepareKey(0);
    const auto result = results_.GetOrLoad(key.value(), rpc ? rpc->deadline : userver::engine::Deadline{}, [&] {
      return std::make_shared<const SerializedResult>(userver::formats::json::MakeObject("seqno", ++generation_));
    });
    const auto& lookup = result.value();
    return lookup.response->MakeSuccessBody(timing.Extra({}, lookup.cached), rpc ? &rpc->id : nullptr);
  }

  userver::logging::LoggerPtr logger_;
  userver::logging::LoggerPtr rpc_logger_;
  mutable userver::cache::ExpirableLruCache<std::string, std::string> cache_{1, 16};
  ton_http::handlers::RequestCache<int, ton_http::handlers::SerializedResultPtr> results_;
  mutable std::atomic<unsigned> posts_{0};
  mutable std::atomic<unsigned> generation_{0};
};

}  // namespace

int main(int argc, char* argv[]) {
  auto components = userver::components::MinimalServerComponentList();
  components.Append<ton_http::middleware::DebugRequestMiddlewareFactory>();
  components.Append<ton_http::middleware::DebugRequestPipelineBuilder>();
  components.Append<DebugRequestTestHandler>();
  components.Append<DebugRequestTestHandler>("handler-debug-request-throttled");
  components.Append<DebugRequestTestHandler>("handler-DetectHash");
  components.Append<DebugRequestTestHandler>("handler-GetMasterchainInfo");
  components.Append<ton_http::handlers::JsonRpcHandler>();
  return userver::utils::DaemonMain(argc, argv, components);
}
