#pragma once

#include "backend.hpp"

#include <optional>

namespace sq::gui {

struct RefreshSelection {
  std::optional<Location> explorer;
  int traceFile = -1;
  int traceFunction = -1;
  int traceParameter = -1;
  bool explorerStale = false;
  bool traceStale = false;
};

// Trace indexes in selection refer to previous. Returned indexes refer to replacement.
// A stale trace selection keeps any ancestors that still identify the same rows.
// The two stale flags are outputs. A different workspace root returns an empty selection.
[[nodiscard]] RefreshSelection restoreRefreshSelection(const Workspace &previous,
                                                        const Workspace &replacement,
                                                        const RefreshSelection &selection);

} // namespace sq::gui
