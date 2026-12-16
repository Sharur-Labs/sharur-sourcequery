#pragma once

#include <functional>
#include <stdexcept>

namespace sq {
class DiscoveryCancelled : public std::runtime_error {
public:
  DiscoveryCancelled() : std::runtime_error("Indexing cancelled") {}
};

namespace detail {
inline void check_cancelled(const std::function<bool()> &cancelled) {
  if (cancelled && cancelled()) {
    throw DiscoveryCancelled();
  }
}
} // namespace detail
} // namespace sq
