#pragma once

#include "model.hpp"

#include <memory>
#include <string_view>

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

struct LifecycleEventSite {
  std::string_view function, kind, symbol;
  int column, position;
  bool ambiguous, needs_symbol;
};

struct LifecycleEventList {
  std::vector<LifecycleEventSite> sites;
  bool limited = false;
};

// The index owns its compact facts; input syntax records can be released after construction.
class LifecycleIndex {
public:
  explicit LifecycleIndex(const std::vector<SourceFile> &files);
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
  // The returned text views borrow this index. Join nodes are not source anchors.
  [[nodiscard]] LifecycleEventList events(std::string_view path, int line, std::size_t limit) const;

private:
  struct Impl;
  std::unique_ptr<const Impl> impl_;
};
} // namespace sq
