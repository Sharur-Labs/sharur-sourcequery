#pragma once

#include "model.hpp"

#include <functional>
#include <memory>

namespace sq {
struct LifecycleAnchor {
  std::string path;
  int line = 0, column = 0;
  std::string symbol;
};

struct LifecyclePoint {
  std::string path, function, kind, symbol, detail, branches;
  int line = 0, column = 0, position = 0;
};

struct LifecycleVisit {
  std::size_t id, hop;
  LifecyclePoint point;
  std::string status;
};

struct LifecycleTransition {
  std::size_t from, to;
  std::string kind;
};

struct LifecycleResult {
  std::vector<LifecycleVisit> visits;
  std::vector<LifecycleTransition> transitions;
  bool reached = false, limited = false;
};

// The index owns its compact facts; input syntax records can be released after construction.
class LifecycleIndex {
public:
  // Optionally record targets in call order before releasing the source records.
  // IDs are one-based definition positions, or zero for an unresolved target.
  using TargetVisitor = std::function<void(std::uint32_t, const char *)>;
  explicit LifecycleIndex(const std::vector<SourceFile> &files, const TargetVisitor &target = {});
  ~LifecycleIndex();
  LifecycleIndex(const LifecycleIndex &) = delete;
  LifecycleIndex &operator=(const LifecycleIndex &) = delete;
  LifecycleIndex(LifecycleIndex &&) noexcept;
  LifecycleIndex &operator=(LifecycleIndex &&) noexcept;

  // An empty destination walks the observable lifecycle. Nonempty anchors use
  // exact byte coordinates, with an optional symbol to disambiguate events.
  [[nodiscard]] LifecycleResult walk(const LifecycleAnchor &source,
                                     const LifecycleAnchor &destination,
                                     std::size_t depth = 32) const;

private:
  struct Impl;
  std::unique_ptr<const Impl> impl_;
};
} // namespace sq
