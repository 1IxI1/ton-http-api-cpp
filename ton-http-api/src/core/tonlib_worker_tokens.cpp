#include "tonlib_worker.h"

namespace ton_http::core {
td::Result<TokenDataResultPtr> TonlibWorker::getTokenData(
  const std::string& address,
  bool skip_verification,
  std::optional<std::int32_t> seqno,
  std::optional<bool> archival,
  multiclient::SessionPtr session
) const {
  if (!session) {
    session = std::make_shared<multiclient::Session>();
  }
  tonlib_api::object_ptr<tonlib_api::ton_blockIdExt> block;
  std::optional<tokens::Snapshot> snapshot;
  if (seqno) {
    if (archival.has_value() && !session->is_valid()) {
      auto options = multiclient::RequestParameters{.mode = multiclient::RequestMode::Single, .archival = archival};
      TRY_RESULT_ASSIGN(session, get_session(options, std::move(session)));
    }
    TRY_RESULT_ASSIGN(block, lookupBlock(ton::masterchainId, ton::shardIdAll, seqno, {}, {}, session));
    if (session->active_workers().size() == 1) {
      snapshot = tokens::Snapshot{
        session->active_workers().front(), block->seqno_, block->root_hash_, block->file_hash_
      };
    }
  }

  auto load = [&](const std::string& account) -> td::Result<tokens::Contract> {
    TRY_RESULT(
      info,
      block ? loadContractAtBlock(account, *block, archival, session) : loadContract(account, {}, archival, session)
    );
    // A later load may select an archival client. Keep this handle on its original client,
    // even if the request that loaded a shared parent finishes before its last reader.
    const auto owner = std::make_shared<multiclient::Session>(*session);
    auto run = [this, owner, archival, id = info->id_](std::string method, tokens::StackBuilder args) {
      auto request = multiclient::RequestFunction<tonlib_api::smc_runGetMethod>{
        .parameters = {.mode = multiclient::RequestMode::Single, .archival = archival},
        .request_creator =
          [id, method = std::move(method), args = std::move(args)] {
            return tonlib_api::make_object<tonlib_api::smc_runGetMethod>(
              id, tonlib_api::make_object<tonlib_api::smc_methodIdName>(method), args ? args() : tokens::Stack{}
            );
          },
        .session = owner
      };
      return send_request_function(std::move(request), false);
    };
    auto forget = [this, owner, archival, id = info->id_]() -> td::Status {
      TRY_STATUS(forgetContract(id, archival, owner));
      return td::Status::OK();
    };
    return tokens::Contract{std::move(run), std::move(forget)};
  };
  return tokens::get_token_data(address, skip_verification, load, token_parents_, snapshot);
}
}  // namespace ton_http::core
