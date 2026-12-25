#pragma once

#include "tonlib-multiclient/multi_client_actor.h"

// Synchronous transport for the session tests only. Use the same selection and
// publication code as the actor, with one callback per simulated node request.
namespace multiclient {
namespace api = ton::tonlib_api;

struct StubConfig {
  WorkerPool& pool;
  size_t& actor_calls;
  std::function<api::object_ptr<api::Object>(size_t, const api::Function&)> reply;
};

class StubClient {
public:
  explicit StubClient(StubConfig config) : config_(std::move(config)) {
  }

  template <template <typename> typename P>
  td::Result<std::int32_t> get_consensus_block() const {
    return td::Status::Error("unexpected consensus query");
  }

  template <template <typename> typename P>
  td::Result<SessionPtr> get_session(const RequestParameters& params, SessionPtr&& session) const {
    ++config_.actor_calls;
    return config_.pool.get_session(params, std::move(session));
  }

  template <typename T, template <typename> typename P>
  td::Result<typename T::ReturnType> send_request_function(RequestFunction<T> request) const {
    ++config_.actor_calls;
    PendingSelection selection(request);
    TRY_RESULT(session, config_.pool.session_for_request(request.parameters, std::move(request.session)));
    CHECK(session->active_workers().size() == 1);
    auto reply = config_.reply(session->active_workers().front(), *request.request_creator());
    selection.commit();
    if (reply->get_id() == api::error::ID) {
      auto error = api::move_object_as<api::error>(std::move(reply));
      return td::Status::Error(error->code_, error->message_);
    }
    return api::move_object_as<typename T::ReturnType::element_type>(std::move(reply));
  }

private:
  StubConfig config_;
};

using MultiClient = StubClient;
using MultiClientConfig = StubConfig;
}  // namespace multiclient
