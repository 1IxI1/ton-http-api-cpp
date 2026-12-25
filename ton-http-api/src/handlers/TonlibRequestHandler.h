#pragma once

#include <memory>
#include <string>

#include "RequestCache.h"
#include "SerializedResult.h"
#include "TonlibHandlerBase.h"
#include "components/TonlibComponent.h"
#include "schemas/v2.hpp"
#include "userver/engine/task/current_task.hpp"
#include "userver/server/request/task_inherited_data.hpp"
#include "userver/yaml_config/merge_schemas.hpp"
#include "utils/exceptions.hpp"

namespace ton_http::handlers {
template <typename Request, typename Response>
class TonlibRequestHandler : public TonlibHandlerBase {
public:
  explicit TonlibRequestHandler(
    const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
  ) :
      TonlibHandlerBase(config, context), cache_(config, context) {
  }

  virtual Request ParseTonlibGetRequest(const HttpRequest& request, RequestContext& context) const = 0;
  virtual Request ParseTonlibPostRequest(const HttpRequest& request, RequestContext& context) const {
    return GetPostParams(request, context).As<Request>();
  }
  virtual td::Status ValidateRequest(const Request&) const {
    return td::Status::OK();
  }
  virtual td::Result<Response> HandleRequestTonlibThrow(Request& request, multiclient::SessionPtr& session) const = 0;

  void ParseTonlibRequestThrow(const HttpRequest& request, RequestContext& context) const {
    if (request.GetMethod() == userver::server::http::HttpMethod::kGet) {
      try {
        context.SetData(std::string{kRequest}, ParseTonlibGetRequest(request, context));
      } catch (std::exception& exc) {
        throw utils::TonlibException(std::string("failed to parse get request: ") + exc.what(), 422);
      }
    } else if (request.GetMethod() == userver::server::http::HttpMethod::kPost) {
      try {
        context.SetData(std::string{kRequest}, ParseTonlibPostRequest(request, context));
      } catch (std::exception& exc) {
        throw utils::TonlibException(std::string("failed to parse post request: ") + exc.what(), 422);
      }
    } else {
      throw utils::TonlibException(std::string("unsupported http method: ") + request.GetMethodStr(), 405);
    }
  }

  std::string ReturnErrorResponse(
    const HttpRequest& request, RequestContext& context, const utils::TonlibException& exc, bool is_malformed
  ) const {
    auto response_body = MakeErrorResponse(request, context, exc);

    if (!is_malformed) {
      LogResponse<userver::logging::Level::kWarning>(request, context, response_body);
    }
    return response_body;
  }

  std::string ReturnTonlibResponse(
    const HttpRequest& request, RequestContext& context, const SerializedResult& result, bool is_cached
  ) const {
    auto response_body = MakeSuccessResponse(request, context, result, is_cached);

    LogResponse(request, context, response_body);
    return response_body;
  }

  std::string HandleRequestThrow(const HttpRequest& request, RequestContext& context) const override {
    context.SetData(std::string{kTiming}, RequestTiming{});

    // parse request
    try {
      ParseTonlibRequestThrow(request, context);
    } catch (const utils::TonlibException& exc) {
      LogMalformedRequest(request, context);
      return ReturnErrorResponse(request, context, exc, true);
    } catch (const std::exception& exc) {
      LogMalformedRequest(request, context);
      return ReturnErrorResponse(
        request, context, utils::TonlibException{std::string("unknown exception: ") + exc.what(), 500}, true
      );
    }

    // validate request
    const auto& tonlib_request = context.GetData<Request>(kRequest);
    if (auto validate_result = ValidateRequest(tonlib_request); validate_result.is_error()) {
      auto error = validate_result.move_as_error();
      return ReturnErrorResponse(
        request,
        context,
        utils::TonlibException{std::string("failed to validate request: ") + error.message().str(), error.code()},
        false
      );
    }

    const auto* rpc = GetRpcCall(context);
    const auto load = [&] {
      // Some methods mutate their input. Keep the original for logging and the
      // cache key, but only copy it and allocate a session for a real call.
      if (rpc) {
        userver::engine::current_task::SetDeadline(rpc->deadline);
      }
      auto input = tonlib_request;
      auto session = CreateSession(context);
      auto response = HandleRequestTonlibThrow(input, session);
      if (response.is_error()) {
        auto error = response.move_as_error();
        throw utils::TonlibException{error.message().str(), error.code()};
      }
      return SerializedResult{response.move_as_ok()};
    };

    try {
      const auto key = cache_.PrepareKey(tonlib_request);
      if (!key) {
        return ReturnTonlibResponse(request, context, load(), false);
      }
      const auto deadline = rpc ? rpc->deadline : userver::server::request::GetTaskInheritedDeadline();
      const auto result = cache_.GetOrLoad(*key, deadline, [&] {
        return std::make_shared<const SerializedResult>(load());
      });
      if (!result) {
        return ReturnErrorResponse(request, context, utils::TonlibException{"request timed out", 504}, false);
      }
      return ReturnTonlibResponse(request, context, *result->response, result->cached);
    } catch (const utils::TonlibException& exc) {
      return ReturnErrorResponse(request, context, exc, false);
    }
  }

  template <userver::logging::Level level = userver::logging::Level::kInfo>
  void LogResponse(
    const HttpRequest& request, RequestContext& context, std::string_view response
  ) const {
    LogJsonResponse(
      request,
      context,
      [&context] {
        const auto& tonlib_request = context.GetData<Request>(kRequest);
        return userver::formats::json::ValueBuilder{tonlib_request}.ExtractValue();
      },
      response,
      level
    );
  }

private:
  RequestCache<Request, SerializedResultPtr> cache_;
};

}  // namespace ton_http::handlers
