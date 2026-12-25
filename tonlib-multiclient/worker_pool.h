#pragma once

#include <chrono>
#include <cstddef>
#include <optional>
#include <random>
#include <utility>
#include <vector>
#include "request.h"
#include "td/utils/Status.h"

namespace multiclient {

struct AliveCheck {
  using Clock = std::chrono::steady_clock;

  bool begin(Clock::time_point now, size_t max_retries) {
    if (pending || retry_count > max_retries) {
      return false;
    }
    if (retry_after) {
      if (now < *retry_after) {
        return false;
      }
      ++retry_count;
      retry_after.reset();
    }
    pending = true;
    return true;
  }

  void finish(bool alive, Clock::time_point now) {
    pending = false;
    if (alive) {
      retry_count = 0;
      retry_after.reset();
    } else {
      retry_after = now + std::chrono::seconds(10);
    }
  }

  bool pending = false;
  size_t retry_count = 0;
  std::optional<Clock::time_point> retry_after;
};

// Owned by one MultiClientActor. Keep the lists sorted so broadcast order and
// explicit index selection are independent of the order of health replies.
class WorkerPool {
public:
  explicit WorkerPool(unsigned seed = std::random_device{}()) : random_(seed) {
  }

  void update(size_t index, bool alive, bool archival);
  td::Result<SessionPtr> get_session(const RequestParameters& options, SessionPtr session);
  td::Result<SessionPtr> session_for_request(const RequestParameters& options, SessionPtr session) {
    if (session && session->is_valid() && !options.avoid_worker) {
      return session;
    }
    return get_session(options, std::move(session));
  }

private:
  std::vector<size_t> select_workers(const RequestParameters& options);

  std::vector<size_t> alive_;
  std::vector<size_t> archival_;
  std::vector<size_t> regular_;
  std::default_random_engine random_;
};

}  // namespace multiclient
