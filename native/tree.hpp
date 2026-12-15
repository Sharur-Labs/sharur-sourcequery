#pragma once

#include "rules.hpp"

#include <functional>
#include <iosfwd>

namespace sq {
class QueryEngine;
struct Result;

struct RuleLabel {
  std::size_t row;
  std::string_view name, message, path;
  std::int64_t line, column;
};

using LabelVisitor = std::function<void(const RuleLabel &)>;

void visit_rule_labels(const Result &result, const std::vector<Rule> &rules,
                       const LabelVisitor &visit);
void print_rule_label(std::ostream &output, const RuleLabel &label);
void print_tree(std::ostream &output, const Result &result, const std::vector<Rule> &rules = {},
                QueryEngine *engine = nullptr);
} // namespace sq
