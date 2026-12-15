#pragma once

#include "extract.hpp"
#include "flow.hpp"

#include <set>
#include <unordered_set>

namespace sq {
// Filter the syntax candidates before building the local binding walk. Only
// formal names and tracked assignment targets can produce parameter uses.
class ParameterReferences {
public:
  ParameterReferences(const Function &function, std::string_view source) : source_(source) {
    for (const auto &parameter : function.parameters) {
      names_.insert(parameter.name);
    }
    for (const auto &assignment : function.assignments) {
      names_.insert(assignment.name);
      targets_.emplace(assignment.line, assignment.column);
    }
  }

  template <class IsRead>
  void add(TSNode node, IsRead is_read, std::string_view spelling = {}) {
    if (ts_node_is_missing(node)) {
      return;
    }
    const auto start = ts_node_start_byte(node);
    const auto name =
        spelling.empty() ? source_.substr(start, ts_node_end_byte(node) - start) : spelling;
    if (names_.count(name) == 0) {
      return;
    }
    const auto point = ts_node_start_point(node);
    const auto line = static_cast<int>(point.row) + 1;
    const auto column = static_cast<int>(point.column) + 1;
    if (is_read(name, targets_.count({line, column}) != 0)) {
      references_.push_back({name, start, line, column});
    }
  }

  void resolve(Function &function, const std::vector<Assignment> &shadow_declarations) const {
    resolve_parameter_uses(function, references_, shadow_declarations);
  }

private:
  std::string_view source_;
  std::unordered_set<std::string_view> names_;
  std::set<std::pair<int, int>> targets_;
  std::vector<ReferenceSite> references_;
};
} // namespace sq
