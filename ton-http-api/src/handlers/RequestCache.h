#pragma once

#include <algorithm>
#include <chrono>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

#include "userver/cache/expirable_lru_cache.hpp"
#include "userver/components/component_config.hpp"
#include "userver/components/component_context.hpp"
#include "userver/components/statistics_storage.hpp"
#include "userver/engine/condition_variable.hpp"
#include "userver/engine/deadline.hpp"
#include "userver/engine/mutex.hpp"
#include "userver/engine/task/cancel.hpp"
#include "userver/utils/cached_hash.hpp"

#include "RequestHash.h"
#include "userver/utils/statistics/entry.hpp"

namespace ton_http::handlers {

template <typename Request, typename Response>
class RequestCache {
public:
  class Key {
  public:
    explicit Key(const Request& request) : value_{0, request} {
      value_.hash = detail::StructuralHash(value_.key);
    }

    std::size_t GetHash() const noexcept {
      return value_.hash;
    }

    bool operator==(const Key& other) const {
      return value_ == other.value_;
    }

  private:
    userver::utils::CachedHash<Request> value_;
  };

  struct Hash {
    std::size_t operator()(const Key& key) const noexcept {
      return key.GetHash();
    }
  };
  struct Equal {
    bool operator()(const Key& lhs, const Key& rhs) const {
      return lhs == rhs;
    }
  };
  using Cache = userver::cache::ExpirableLruCache<Key, Response, Hash, Equal>;

  struct Lookup {
    Response response;
    bool cached;
  };

  RequestCache(
    const userver::components::ComponentConfig& config, const userver::components::ComponentContext& context
  ) {
    // All sendBoc variants are writes, including when a custom config enables caching.
    if constexpr (std::is_same_v<Request, schemas::v2::SendBocRequest>) {
      return;
    }
    const auto cache_ways = config["cache_ways"].As<std::size_t>(16);
    const auto cache_size = config["cache_size"].As<std::size_t>(10000);
    const auto cache_ttl = config["cache_ttl"].As<std::chrono::milliseconds>(0);
    if (config["cache_enabled"].As<bool>(false)) {
      if (cache_size <= 0) {
        throw std::runtime_error("cache_size must be positive when cache is enabled");
      }
      if (cache_ways <= 0) {
        throw std::runtime_error("cache_ways must be positive when cache is enabled");
      }
      if (cache_ttl.count() < 0) {
        throw std::runtime_error("cache_ttl must be non-negative when cache is enabled");
      }
      const auto way_size = std::max(cache_size / cache_ways, 1ul);
      cache_ = std::make_unique<Cache>(cache_ways, way_size);
      cache_->SetMaxLifetime(cache_ttl);
      shard_count_ = cache_ways;
      shards_ = std::make_unique<Shard[]>(shard_count_);
      cache_stats_holder_ = context.FindComponent<userver::components::StatisticsStorage>().GetStorage().RegisterWriter(
        "cache",
        [cache = cache_.get()](userver::utils::statistics::Writer& writer) { writer = *cache; },
        {{"cache_name", std::string{userver::components::GetCurrentComponentName(context)}}}
      );
    }
  }

  RequestCache(const RequestCache&) = delete;
  RequestCache& operator=(const RequestCache&) = delete;
  RequestCache(RequestCache&&) = delete;
  RequestCache& operator=(RequestCache&&) = delete;

  ~RequestCache() {
    // Wait for statistics readers before destroying the cache they access.
    cache_stats_holder_.Unregister();
  }

  std::optional<Key> PrepareKey(const Request& request) const {
    if (!cache_) {
      return std::nullopt;
    }
    return Key{request};
  }

  std::optional<Response> Get(const std::optional<Key>& key) const {
    if (!cache_ || !key) {
      return std::nullopt;
    }
    return cache_->GetOptionalNoUpdate(*key);
  }

  void Put(const std::optional<Key>& key, const Response& response) const {
    if (cache_ && key) {
      cache_->Put(*key, response);
    }
  }

  // A waiter owns its deadline and never cancels the loader. Only complete,
  // successful responses enter the LRU; current waiters also share backend errors.
  template <typename Loader>
  std::optional<Lookup> GetOrLoad(const Key& key, userver::engine::Deadline deadline, Loader&& load) const {
    if (!cache_) {
      return Lookup{load(), false};
    }
    const auto cancelled = [deadline] {
      return deadline.IsReached() || userver::engine::current_task::ShouldCancel();
    };
    auto& shard = shards_[key.GetHash() % shard_count_];
    for (;;) {
      // Check and register under one lock to close the miss/publication race.
      // Never hold the lock over a Tonlib call or serialization.
      std::unique_lock lock{shard.mutex};
      if (cancelled()) {
        return std::nullopt;
      }
      if (auto hit = cache_->GetOptionalNoUpdate(key)) {
        return Lookup{std::move(*hit), true};
      }
      if (const auto it = shard.loading.find(key); it != shard.loading.end()) {
        const auto pending = it->second;
        if (!pending->ready.WaitUntil(lock, deadline, [&] { return pending->done; }) || cancelled()) {
          return std::nullopt;
        }
        if (pending->error) {
          std::rethrow_exception(pending->error);
        }
        if (pending->response) {
          return Lookup{*pending->response, true};
        }
        // The loader itself was cancelled. A remaining caller may take over.
        continue;
      }

      const auto pending = std::make_shared<Pending>();
      shard.loading.emplace(key, pending);
      lock.unlock();

      std::exception_ptr error;
      try {
        auto response = load();
        cache_->Put(key, response);
        pending->response.emplace(std::move(response));
      } catch (...) {
        error = std::current_exception();
      }

      lock.lock();
      const bool timed_out = cancelled();
      if (error && !timed_out) {
        pending->error = error;
      }
      pending->done = true;
      shard.loading.erase(key);
      lock.unlock();
      pending->ready.NotifyAll();
      if (timed_out) {
        return std::nullopt;
      }
      if (error) {
        std::rethrow_exception(error);
      }
      return Lookup{*pending->response, false};
    }
  }

private:
  struct Pending {
    userver::engine::ConditionVariable ready;
    bool done{false};
    std::optional<Response> response;
    std::exception_ptr error;
  };

  struct Shard {
    userver::engine::Mutex mutex;
    std::unordered_map<Key, std::shared_ptr<Pending>, Hash, Equal> loading;
  };

  std::unique_ptr<Cache> cache_;
  std::size_t shard_count_{0};
  std::unique_ptr<Shard[]> shards_;
  userver::utils::statistics::Entry cache_stats_holder_;
};

}  // namespace ton_http::handlers
