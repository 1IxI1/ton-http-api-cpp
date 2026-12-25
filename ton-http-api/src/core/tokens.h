#pragma once

#include <algorithm>
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "td/utils/Status.h"
#include "types.hpp"

namespace ton_http::core::tokens {

using Stack = std::vector<tonlib_api::object_ptr<tonlib_api::tvm_StackEntry>>;
using StackBuilder = std::function<Stack()>;
using Query = std::function<td::Result<tonlib_api::smc_runGetMethod::ReturnType>(std::string, StackBuilder)>;

// Both operations must target the TONlib client that returned the handle.
struct Contract {
  Query run;
  std::function<td::Status()> forget;
};
using Load = std::function<td::Result<Contract>(const std::string&)>;

struct Snapshot {
  std::size_t client;
  std::int32_t seqno;
  std::string root_hash;
  std::string file_hash;
  auto operator<=>(const Snapshot&) const = default;
};

// One registry per TonlibWorker. Only overlapping checks at a pinned masterchain block can share a parent.
class ParentContracts {
public:
  td::Status verify(
    const std::optional<Snapshot>& snapshot,
    const std::string& address,
    const Load& load,
    const std::function<td::Status(const Query&)>& check
  );

private:
  struct Group;
  std::mutex mutex_;
  std::map<std::pair<Snapshot, std::string>, std::shared_ptr<Group>> groups_;
};

td::Result<TokenDataResultPtr> get_token_data(
  const std::string& address,
  bool skip_verification,
  const Load& load,
  ParentContracts& parents,
  const std::optional<Snapshot>& snapshot
);

}  // namespace ton_http::core::tokens
