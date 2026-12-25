#pragma once

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "common/refint.h"
#include "td/utils/Status.h"
#include "tonlib-multiclient/request.h"
#include "types.hpp"

namespace ton_http::core::runmethod {

using Stack = std::vector<tonlib_api::object_ptr<tonlib_api::tvm_StackEntry>>;
enum class Format { Legacy, Std };

// The request creator must be copyable and can outlive the HTTP handler. Only a
// single worker may consume the stack, once, on the client that loaded the handle.
template <typename Load, typename Send, typename Forget>
td::Result<RunGetMethodResult> Execute(
  const std::string& method, std::shared_ptr<Stack> stack, Format format, Load load, Send send, Forget forget
) {
  TRY_RESULT(info, load());
  const auto id = info->id_;
  auto run = [&]() -> td::Result<RunGetMethodResult> {
    auto request = multiclient::RequestFunction<tonlib_api::smc_runGetMethod>{
      .parameters = {.mode = multiclient::RequestMode::Single},
      .request_creator =
        [id, method, stack = std::move(stack)] {
          auto number = td::string_to_int256(method);
          if (number.is_null()) {
            return tonlib_api::make_object<tonlib_api::smc_runGetMethod>(
              id, tonlib_api::make_object<tonlib_api::smc_methodIdName>(method), std::move(*stack)
            );
          }
          return tonlib_api::make_object<tonlib_api::smc_runGetMethod>(
            id, tonlib_api::make_object<tonlib_api::smc_methodIdNumber>(number->to_long()), std::move(*stack)
          );
        }
    };
    TRY_RESULT(result, send(std::move(request)));
    if (format == Format::Std) {
      return RunGetMethodResult{std::move(result), nullptr};
    }

    auto state_request = multiclient::RequestFunction<tonlib_api::smc_getRawFullAccountState>{
      .parameters = {.mode = multiclient::RequestMode::Single},
      .request_creator = [id] { return tonlib_api::make_object<tonlib_api::smc_getRawFullAccountState>(id); }
    };
    TRY_RESULT(state, send(std::move(state_request)));
    return RunGetMethodResult{std::move(result), std::move(state)};
  };

  // Release the loaded handle even when execution or the legacy state lookup failed.
  auto result = run();
  TRY_STATUS(forget(id));
  return result;
}

}  // namespace ton_http::core::runmethod
