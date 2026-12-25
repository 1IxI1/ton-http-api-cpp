#include "worker_pool.h"

#include <algorithm>
#include <iterator>
#include "td/utils/logging.h"

namespace multiclient {
namespace {

void set_membership(std::vector<size_t>& indices, size_t index, bool include) {
  const auto it = std::lower_bound(indices.begin(), indices.end(), index);
  const bool present = it != indices.end() && *it == index;
  if (include && !present) {
    indices.insert(it, index);
  } else if (!include && present) {
    indices.erase(it);
  }
}

}  // namespace

void WorkerPool::update(size_t index, bool alive, bool archival) {
  set_membership(alive_, index, alive);
  set_membership(archival_, index, alive && archival);
  set_membership(regular_, index, alive && !archival);
}

td::Result<SessionPtr> WorkerPool::get_session(const RequestParameters& options, SessionPtr session) {
  auto indices = select_workers(options);
  if (indices.empty()) {
    return td::Status::Error(542, "no workers available (" + options.to_string() + ")");
  }
  if (session) {
    session->set_active_workers(std::move(indices));
    return session;
  }
  return std::make_shared<Session>(std::move(indices));
}

std::vector<size_t> WorkerPool::select_workers(const RequestParameters& options) {
  if (!options.are_valid()) {
    LOG(WARNING) << "invalid request parameters";
    return {};
  }
  const auto& candidates = !options.archival.has_value() ? alive_ : (*options.archival ? archival_ : regular_);
  if (candidates.empty()) {
    return {};
  }

  if (options.mode == RequestMode::Single) {
    if (options.lite_server_indexes) {
      const auto index = options.lite_server_indexes->front();
      if (!std::binary_search(candidates.begin(), candidates.end(), index)) {
        return {};
      }
      return {index};
    }

    auto pos = std::uniform_int_distribution<size_t>(0, candidates.size() - 1)(random_);
    if (candidates.size() > 1 && options.avoid_worker == candidates[pos]) {
      // Draw uniformly from the remaining positions, skipping the failed one.
      const auto retry = std::uniform_int_distribution<size_t>(0, candidates.size() - 2)(random_);
      pos = retry < pos ? retry : retry + 1;
    }
    return {candidates[pos]};
  }

  if (options.mode == RequestMode::Broadcast) {
    return candidates;
  }

  std::vector<size_t> result;
  if (options.lite_server_indexes) {
    auto indices = *options.lite_server_indexes;
    std::sort(indices.begin(), indices.end());
    result.reserve(std::min(indices.size(), candidates.size()));
    std::set_intersection(
      candidates.begin(), candidates.end(), indices.begin(), indices.end(), std::back_inserter(result)
    );
  } else {
    result = candidates;
  }
  std::shuffle(result.begin(), result.end(), random_);
  if (options.clients_number) {
    result.resize(std::min(*options.clients_number, result.size()));
  }
  return result;
}

}  // namespace multiclient
