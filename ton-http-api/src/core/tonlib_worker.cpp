#include "tonlib_worker.h"
#include "userver/formats/json.hpp"
#include "utils/common.hpp"


namespace ton_http::core {
td::Result<multiclient::SessionPtr> TonlibWorker::get_session(
  const multiclient::RequestParameters& options, multiclient::SessionPtr&& session
) const {
  return tonlib_.get_session<userver::engine::Promise>(options, std::move(session));
}

td::Result<std::unique_ptr<tonlib_api::smc_info>> TonlibWorker::loadContract(
  const std::string& address,
  std::optional<std::int32_t> seqno,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  if (session == nullptr && archival.has_value()) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, nullptr), "Failed to get session: ");
  }
  tonlib_api::object_ptr<tonlib_api::ton_blockIdExt> with_block;
  if (seqno.has_value()) {
    TRY_RESULT_ASSIGN(
      with_block, lookupBlock(ton::masterchainId, ton::shardIdAll, seqno.value(), std::nullopt, std::nullopt, session)
    );
  }
  if (!with_block) {
    auto request = multiclient::RequestFunction<tonlib_api::smc_load>{
      .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
      .request_creator =
        [address]() {
          return tonlib_api::make_object<tonlib_api::smc_load>(
            tonlib_api::make_object<tonlib_api::accountAddress>(address)
          );
        },
      .session = session
    };
    return send_request_function(std::move(request), true);
  }
  auto request = multiclient::RequestFunction<tonlib_api::withBlock>{
    .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
    .request_creator =
      [address_ = address,
       workchain_ = with_block->workchain_,
       shard_ = with_block->shard_,
       seqno_ = with_block->seqno_,
       root_hash_ = with_block->root_hash_,
       file_hash_ = with_block->file_hash_] {
        return tonlib_api::make_object<tonlib_api::withBlock>(
          tonlib_api::make_object<tonlib_api::ton_blockIdExt>(workchain_, shard_, seqno_, root_hash_, file_hash_),
          tonlib_api::make_object<tonlib_api::smc_load>(tonlib_api::make_object<tonlib_api::accountAddress>(address_))
        );
      },
    .session = session
  };
  TRY_RESULT(result, send_request_function(std::move(request), false));
  return ton::move_tl_object_as<tonlib_api::smc_info>(result);
}
td::Result<std::unique_ptr<tonlib_api::ok>> TonlibWorker::forgetContract(
  std::int64_t id, std::optional<bool> archival, multiclient::SessionPtr session
) const {
  auto request = multiclient::RequestFunction<tonlib_api::smc_forget>{
    .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
    .request_creator = [id]() { return tonlib_api::make_object<tonlib_api::smc_forget>(id); },
    .session = session
  };
  return send_request_function(std::move(request), true);
}
td::Result<RunGetMethodResult> TonlibWorker::runGetMethod(
  const std::string& address,
  const std::string& method_name,
  std::shared_ptr<runmethod::Stack> stack,
  runmethod::Format format,
  std::optional<std::int32_t> seqno,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  if (!session) {
    auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
    TRY_RESULT_PREFIX_ASSIGN(session, get_session(options, nullptr), "Failed to get session: ");
  } else if (session->active_workers().size() > 1) {
    return td::Status::Error(500, "Get method requires a single tonlib worker");
  }
  return runmethod::Execute(
    method_name,
    std::move(stack),
    format,
    [&] { return loadContract(address, seqno, archival, session); },
    [&](auto request) {
      request.parameters.archival = archival;
      request.session = session;
      return send_request_function(std::move(request), false);
    },
    [&](std::int64_t id) { return forgetContract(id, archival, session); }
  );
}
}  // namespace ton_http::core
