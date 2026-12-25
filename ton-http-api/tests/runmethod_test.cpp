#include <iostream>
#include <stdexcept>
#include <string>
#include <type_traits>

#include "converters/runmethod.hpp"
#include "handlers/SerializedResult.h"

namespace {
namespace api = ton::tonlib_api;
namespace converters = ton_http::converters;
namespace json = userver::formats::json;
namespace runmethod = ton_http::core::runmethod;
namespace schemas = ton_http::schemas::v2;
using ton_http::handlers::SerializedResult;
using runmethod::Format;

void Check(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

struct FakeTonlib {
  std::string calls;
  std::string fail;

  auto Execute(Format format, std::shared_ptr<runmethod::Stack> stack) {
    return runmethod::Execute(
      "active_election_id",
      std::move(stack),
      format,
      [&]() -> td::Result<api::smc_load::ReturnType> {
        calls += "load";
        if (fail == "load") {
          return td::Status::Error(504, "load");
        }
        return api::make_object<api::smc_info>(42);
      },
      [&]<typename T>(multiclient::RequestFunction<T> request) -> td::Result<typename T::ReturnType> {
        Check(request.parameters.mode == multiclient::RequestMode::Single, "unexpected fan-out");
        auto creator = request.request_creator;
        auto query = creator();
        Check(query->id_ == 42, "wrong contract handle");
        if constexpr (std::is_same_v<T, api::smc_runGetMethod>) {
          calls += " run";
          if (fail == "run") {
            return td::Status::Error(504, "run");
          }
          return api::make_object<api::smc_runResult>(17, std::move(query->stack_), 0);
        } else {
          static_assert(std::is_same_v<T, api::smc_getRawFullAccountState>);
          calls += " state";
          if (fail == "state") {
            return td::Status::Error(504, "state");
          }
          auto state = api::make_object<api::raw_fullAccountState>();
          const std::string hash(32, 'a');
          state->block_id_ = api::make_object<api::ton_blockIdExt>(0, 1, 23, hash, hash);
          state->last_transaction_id_ = api::make_object<api::internal_transactionId>(99, hash);
          return state;
        }
      },
      [&](std::int64_t id) -> td::Result<api::smc_forget::ReturnType> {
        calls += " forget";
        Check(id == 42, "forgot a different contract");
        if (fail == "forget") {
          return td::Status::Error(504, "forget");
        }
        return api::make_object<api::ok>();
      }
    );
  }
};

template <typename Entries, typename Parser>
auto Echo(Format format, const Entries& entries, Parser parse) {
  int parses = 0;
  auto stack = converters::PrepareStack(entries, [&](const auto& items) {
                 ++parses;
                 return parse(items);
               }).move_as_ok();
  const auto* data = stack->data();
  FakeTonlib client;
  auto result = client.Execute(format, std::move(stack)).move_as_ok();
  Check(client.calls == (format == Format::Std ? "load run forget" : "load run state forget"), "wrong call order");
  Check(parses == 1 && data == result.result->stack_.data(), "input stack was rebuilt");
  return result;
}

void CheckLegacy() {
  auto request = json::FromString(R"({
    "address":"EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9c", "method":"active_election_id",
    "stack":[["num","7"],["tvm.Cell","te6ccgEBAQEAAgAAAA=="],["tvm.Slice","te6ccgEBAQEAAgAAAA=="]]
  })").As<schemas::RunGetMethodRequest>();
  const auto result = Echo(Format::Legacy, request.stack, converters::LegacyTvmStackParse);
  auto legacy = converters::Convert(result, request.preserve_slice_type);
  auto body = json::FromString(SerializedResult{legacy}.MakeSuccessBody("test"));
  const auto response = body.As<schemas::RunGetMethodResponse>();
  const auto rpc = body.As<schemas::TonlibResponse>();
  Check(std::holds_alternative<schemas::RunGetMethodResult>(rpc.result), "wrong legacy JSON-RPC result");
  Check(response.ok && response.result.block_id.seqno == 23, "missing block ID");
  Check(response.result.last_transaction_id.lt == 99, "missing last transaction ID");
  Check(body["result"]["stack"][0] == json::FromString(R"(["num","0x7"])"), "wrong legacy number");
  Check(body["result"]["stack"][1][0].As<std::string>() == "cell", "wrong cell tag");
  Check(body["result"]["stack"][1] == body["result"]["stack"][2], "legacy slice tag changed by default");

  const auto preserved = converters::Convert(result, true);
  auto roundtrip = converters::LegacyTvmStackParse(preserved.stack);
  Check(roundtrip.size() == 3 && roundtrip[0]->get_id() == api::tvm_stackEntryNumber::ID, "wrong argument order");
  Check(roundtrip[1]->get_id() == api::tvm_stackEntryCell::ID, "cell type lost");
  Check(roundtrip[2]->get_id() == api::tvm_stackEntrySlice::ID, "slice type lost");
}

void CheckNestedStack() {
  const auto input = json::FromString(R"({
    "address":"EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9c", "method":"active_election_id",
    "stack":[{"@type":"tvm.stackEntryList","list":{"@type":"tvm.list","elements":[
      {"@type":"tvm.stackEntryTuple","tuple":{"@type":"tvm.tuple","elements":[
        {"@type":"tvm.stackEntryNumber","number":{"@type":"tvm.numberDecimal","number":"12345678901234567890"}},
        {"@type":"tvm.stackEntryCell","cell":{"@type":"tvm.cell","bytes":"te6ccgEBAQEAAgAAAA=="}}
      ]}},
      {"@type":"tvm.stackEntryTuple","tuple":{"@type":"tvm.tuple","elements":[
        {"@type":"tvm.stackEntrySlice","slice":{"@type":"tvm.slice","bytes":"te6ccgEBAQEAAgAAAA=="}},
        {"@type":"tvm.stackEntryNumber","number":{"@type":"tvm.numberDecimal","number":"-7"}}
      ]}}
    ]}}]
  })");
  auto request = input.As<schemas::RunGetMethodStdRequest>();
  const auto result = Echo(Format::Std, request.stack, converters::TvmStackParse);
  Check(!result.state, "unexpected state for Std");
  auto standard = converters::Convert<schemas::RunGetMethodStdResult>(result.result);
  auto body = json::FromString(SerializedResult{standard}.MakeSuccessBody("test"));
  const auto response = body.As<schemas::RunGetMethodStdResponse>();
  const auto rpc = body.As<schemas::TonlibResponse>();
  Check(std::holds_alternative<schemas::RunGetMethodStdResult>(rpc.result), "wrong Std JSON-RPC result");
  Check(response.ok && response.result.exit_code == 0 && response.result.gas_used == 17, "wrong Std result");
  Check(body["result"]["stack"] == input["stack"], "typed list changed");

  const auto list = converters::Convert<schemas::LegacyStackEntry>(result.result->stack_.front());
  const auto& elements = std::get<userver::utils::Box<schemas::TvmList>>(list[1]);
  Check(std::get<std::string>(list[0]) == "list", "wrong legacy list tag");
  Check(json::ValueBuilder{*elements}.ExtractValue() == input["stack"][0]["list"], "legacy list changed");
}

void CheckFailures() {
  for (auto format : {Format::Std, Format::Legacy}) {
    FakeTonlib client;
    client.fail = "load";
    Check(client.Execute(format, std::make_shared<runmethod::Stack>()).is_error(), "load error lost");
    Check(client.calls == "load", "used an unloaded handle");
    client.calls.clear();
    client.fail = "run";
    Check(client.Execute(format, std::make_shared<runmethod::Stack>()).is_error(), "run error lost");
    Check(client.calls == "load run forget", "wrong cleanup after run error");
    client.calls.clear();
    client.fail = "forget";
    Check(client.Execute(format, std::make_shared<runmethod::Stack>()).is_error(), "forget error lost");
  }
  FakeTonlib client;
  client.fail = "state";
  Check(client.Execute(Format::Legacy, std::make_shared<runmethod::Stack>()).is_error(), "state error lost");
  Check(client.calls == "load run state forget", "wrong cleanup after state error");
}
}  // namespace

int main() {
  try {
    CheckLegacy();
    CheckNestedStack();
    CheckFailures();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
