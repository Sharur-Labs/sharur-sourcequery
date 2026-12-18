#include "syntax.hpp"

namespace sq {
namespace {
// Tree-sitter nests #elif and #else inside the previous arm. Keep that chain
// for context (an #else alone doesn't identify the corresponding condition).
struct Guard {
  int first, last;
  std::string_view directive;
  std::size_t parent; // One-based, zero outside conditional compilation.
};

std::string guard_path(const std::vector<Guard> &guards, int line) {
  const auto after = std::upper_bound(guards.begin(), guards.end(), line,
                                     [](int row, const Guard &guard) { return row < guard.first; });
  std::vector<std::string_view> path;
  for (std::size_t id = after - guards.begin(); id != 0; id = guards[id - 1].parent) {
    const auto &guard = guards[id - 1];
    if (line <= guard.last) {
      path.push_back(guard.directive);
    }
  }
  std::string result;
  for (auto it = path.rbegin(); it != path.rend(); ++it) {
    if (!result.empty()) {
      result += " > ";
    }
    result += *it;
  }
  return result;
}
} // namespace

void cpp_guards(SourceFile &file, TSNode root, std::string_view source) {
  if (source.find('#') == std::string_view::npos) {
    return;
  }
  std::vector<Guard> guards;
  syntax::walk(root, [&](TSNode node, const auto &) {
    using namespace lifecycle_syntax;
    if (among(node, {"preproc_if", "preproc_ifdef", "preproc_elif", "preproc_elifdef",
                     "preproc_else"})) {
      auto end = child(node, "condition");
      if (ts_node_is_null(end)) {
        end = child(node, "name");
      }
      if (ts_node_is_null(end)) {
        end = ts_node_child(node, 0); // #else
      }
      if (!ts_node_is_null(end)) {
        const int first = static_cast<int>(ts_node_start_point(node).row) + 1;
        const int last = static_cast<int>(ts_node_end_point(node).row) + 1;
        const auto start = ts_node_start_byte(node);
        auto parent = guards.size();
        while (parent != 0 && guards[parent - 1].last < first) {
          parent = guards[parent - 1].parent;
        }
        guards.push_back({first, last, source.substr(start, ts_node_end_byte(end) - start), parent});
      }
    }
    return true;
  });
  if (guards.empty()) {
    return;
  }
  for (auto &function : file.functions) {
    function.preprocessor = guard_path(guards, function.line);
    for (auto &parameter : function.parameters) {
      parameter.preprocessor = guard_path(guards, parameter.line);
    }
    for (auto &call : function.calls) {
      call.preprocessor = guard_path(guards, call.line);
    }
    for (auto &assignment : function.assignments) {
      assignment.preprocessor = guard_path(guards, assignment.line);
    }
    for (auto &returned : function.returns) {
      returned.preprocessor = guard_path(guards, returned.line);
    }
  }
}
} // namespace sq
