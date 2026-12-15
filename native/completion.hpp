#pragma once

#include "sql.hpp"

namespace sq {
struct CompletionSuggestion {
  std::string replacement;
  std::string display;
};

struct CompletionResult {
  std::size_t replace_begin;
  std::size_t replace_end;
  std::vector<CompletionSuggestion> suggestions;
  // Use the list for display when a lookup or result limit could hide matches.
  bool incomplete = false;
};

// The cursor and replacement range are UTF-8 byte offsets. Pass any pending
// lines before the editable line and adjust the cursor by their byte length.
// Use the active index generation and its session bindings. Give concurrent
// query workers their own QueryEngine readers, as for other engine operations.
[[nodiscard]] CompletionResult complete(std::string_view line, std::size_t cursor,
                                         const QueryEngine *engine = nullptr,
                                         const Bindings &bindings = {});

namespace detail {
enum class CompletionName { function, parameter, file, callee, language };
struct CompletionMatches {
  Names names;
  bool incomplete = false;
};
}
} // namespace sq
