#pragma once

#include <chrono>
#include <cstddef>
#include <ctime>
#include <span>
#include <sstream>
#include <string>

namespace ton_http::handlers {

// Measure the entire request, including validation and any wait for another
// reader. Only the caller that actually invoked Tonlib has worker ids.
struct RequestTiming {
  using Clock = std::chrono::steady_clock;
  Clock::time_point start{Clock::now()};

  std::string Extra(
    std::span<const std::size_t> workers,
    bool cached,
    std::time_t timestamp = std::time(nullptr),
    Clock::time_point end = Clock::now()
  ) const {
    std::ostringstream result;
    result << timestamp << ':';
    if (workers.empty()) {
      result << '_';
    }
    for (std::size_t i = 0; i < workers.size(); ++i) {
      if (i) {
        result << ',';
      }
      result << workers[i];
    }
    result << ':' << std::chrono::duration_cast<std::chrono::microseconds>(end - start).count() / 1000.0;
    if (cached) {
      result << ":c";
    }
    return result.str();
  }
};

}  // namespace ton_http::handlers
