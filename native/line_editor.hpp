#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace sq {
struct LineCompletion {
  struct Suggestion {
    std::string replacement;
    std::string display;
  };

  // Byte offsets in the current editable line.
  std::size_t replace_begin = 0;
  std::size_t replace_end = 0;
  std::vector<Suggestion> suggestions;
  bool incomplete = false;
};

using LineCompleter = std::function<LineCompletion(std::string_view, std::size_t)>;

class LineEditor {
public:
  enum class Status { line, eof, error };

  virtual ~LineEditor() = default;
  virtual Status read(const char *prompt, std::string &line, const LineCompleter &complete) = 0;
  virtual void remember(const std::string &line) = 0;
};
} // namespace sq
