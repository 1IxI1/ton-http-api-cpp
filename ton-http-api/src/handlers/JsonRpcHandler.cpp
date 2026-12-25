#include "JsonRpcHandler.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <string_view>
#include <utility>

#include "SerializedResult.h"
#include "middleware/DebugRequestMiddleware.h"
#include "userver/engine/task/cancel.hpp"
#include "userver/logging/json_string.hpp"
#include "userver/logging/log.hpp"
#include "userver/server/request/task_inherited_data.hpp"
#include "utils/exceptions.hpp"

namespace ton_http::handlers {
namespace {

// Aliases can have their own cache and behavior (notably the three sendBoc routes).
constexpr std::array<std::pair<std::string_view, std::string_view>, 39> kAllowedMethods = {{
  {"detectAddress", "handler-DetectAddress"},
  {"detectHash", "handler-DetectHash"},
  {"packAddress", "handler-PackAddress"},
  {"unpackAddress", "handler-UnpackAddress"},
  {"getAddressInformation", "handler-GetAddressInformation"},
  {"getExtendedAddressInformation", "handler-GetExtendedAddressInformation"},
  {"getShardAccountCell", "handler-GetShardAccountCellHandler"},
  {"getWalletInformation", "handler-GetWalletInformation"},
  {"getAddressBalance", "handler-GetAddressBalance"},
  {"getAddressState", "handler-GetAddressState"},
  {"getTokenData", "handler-GetTokenData"},
  {"dnsResolve", "handler-DnsResolve"},
  {"getMasterchainInfo", "handler-GetMasterchainInfo"},
  {"getMasterchainInfoExt", "handler-GetMasterchainInfoExt"},
  {"getMasterchainBlockSignatures", "handler-GetMasterchainBlockSignatures"},
  {"getShardBlockProof", "handler-GetShardBlockProof"},
  {"getConsensusBlock", "handler-GetConsensusBlock"},
  {"lookupBlock", "handler-LookupBlock"},
  {"getShards", "handler-GetShards"},
  {"shards", "handler-Shards"},
  {"getBlock", "handler-GetBlock"},
  {"getBlockHeader", "handler-GetBlockHeader"},
  {"getOutMsgQueueSize", "handler-GetOutMsgQueueSize"},
  {"getBlockTransactions", "handler-GetBlockTransactions"},
  {"getBlockTransactionsExt", "handler-GetBlockTransactionsExt"},
  {"getTransactions", "handler-GetTransactions"},
  {"getTransactionsStd", "handler-GetTransactionsStd"},
  {"tryLocateResultTx", "handler-TryLocateResultTx"},
  {"tryLocateTx", "handler-TryLocateTx"},
  {"tryLocateSourceTx", "handler-TryLocateSourceTx"},
  {"getConfigParam", "handler-GetConfigParam"},
  {"getConfigAll", "handler-GetConfigAll"},
  {"getLibraries", "handler-GetLibraries"},
  {"runGetMethod", "handler-RunGetMethod"},
  {"runGetMethodStd", "handler-RunGetMethodStd"},
  {"sendBoc", "handler-SendBoc"},
  {"sendBocReturnHash", "handler-SendBocReturnHash"},
  {"sendBocReturnHashNoError", "handler-SendBocReturnHashNoError"},
  {"estimateFee", "handler-EstimateFee"},
}};

}  // namespace

JsonRpcHandler::JsonRpcHandler(
  const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
) :
    HttpHandlerBase(config, context),
    logger_(context.FindComponent<userver::components::Logging>().GetLogger(
      config["logger"].As<std::string>("api-v2-jsonrpc")
    )) {
  for (const auto& [method, component] : kAllowedMethods) {
    if (const auto* handler = context.FindComponentOptional<JsonRpcMethod>(component)) {
      methods_.emplace(method, handler);
    }
  }
}

std::string JsonRpcHandler::HandleRequestThrow(const HttpRequest& request, RequestContext& context) const {
  namespace json = userver::formats::json;
  json::Value id;
  auto& http_response = request.GetHttpResponse();
  const auto error = [&](std::string_view message, int code) {
    http_response.SetStatus(static_cast<userver::server::http::HttpStatus>(code));
    http_response.SetContentType(userver::http::content_type::kApplicationJson);
    return MakeErrorBody(message, code, "_", &id);
  };
  if (request.GetMethod() == userver::server::http::HttpMethod::kGet) {
    return error("method GET is not supported", 405);
  }

  json::Value envelope;
  try {
    envelope = json::FromString(request.RequestBody());
  } catch (const json::Exception&) {
    return error("failed to parse JSON-RPC request", 422);
  }
  if (!envelope.IsObject()) {
    return error("JSON-RPC request must be an object", 422);
  }
  if (envelope.HasMember("id")) {
    const auto value = envelope["id"];
    if (!value.IsString() && !value.IsInt64() && !value.IsUInt64() && !value.IsDouble() && !value.IsNull()) {
      return error("id must be a string, number or null", 422);
    }
    id = value;
  }
  if (!envelope["method"].IsString()) {
    return error("method must be a string", 422);
  }
  const auto method = envelope["method"].As<std::string>();
  const auto handler = methods_.find(method);
  if (handler == methods_.end()) {
    return error("method is not supported", 404);
  }
  auto params = envelope["params"];
  if (!params.IsObject()) {
    if (params.IsArray() && !params.IsEmpty()) {
      return error("params must contain an object", 422);
    }
    // Missing params, [] and scalar values historically mean an empty object.
    params = json::MakeObject();
  }

  // Retain the former internal HTTP timeout without extending a shorter client deadline.
  const auto deadline = std::min(
    userver::server::request::GetTaskInheritedDeadline(),
    userver::engine::Deadline::FromDuration(std::chrono::seconds{10})
  );
  context.SetData(
    std::string{JsonRpcMethod::kRpcCall}, JsonRpcCall{std::move(params), id, "/api/v2/" + method, deadline}
  );
  std::string body;
  try {
    body = handler->second->HandleRequestThrow(request, context);
  } catch (const utils::TonlibException& exc) {
    body = error(exc.message(), exc.code());
  } catch (const std::exception& exc) {
    if (deadline.IsReached()) {
      body = error("request timed out", 504);
    } else if (userver::engine::current_task::ShouldCancel()) {
      throw;
    } else {
      LOG_ERROR_TO(*logger_) << "JSON-RPC method " << method << " failed: " << exc;
      body = error("internal server error", 500);
    }
  }
  middleware::LogDebugRequest(context, *logger_, [&] {
    userver::logging::LogExtra extra;
    extra.Extend("http_method", request.GetMethodStr());
    extra.Extend("api_method", request.GetRequestPath());
    extra.Extend("http_status", static_cast<int>(http_response.GetStatus()));
    extra.Extend("request", envelope);
    extra.Extend("response", userver::logging::JsonString{body});
    return extra;
  });
  return body;
}

userver::yaml_config::Schema JsonRpcHandler::GetStaticConfigSchema() {
  return userver::yaml_config::MergeSchemas<HttpHandlerBase>(R"(
type: object
description: jsonRPC handler config
additionalProperties: false
properties:
  logger:
    type: string
    description: logger name
  port:
    type: integer
    description: unused, accepted for compatibility with existing configurations
)");
}

}  // namespace ton_http::handlers
