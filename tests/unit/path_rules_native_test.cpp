#include "sql.hpp"
#include "tree.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <tuple>

namespace {
using Int = std::int64_t;
using LocatedLabel = std::tuple<std::size_t, std::string, std::string, Int, Int>;

std::vector<LocatedLabel> collect(const sq::Result &result, const std::vector<sq::Rule> &rules) {
  std::vector<LocatedLabel> labels;
  sq::visit_rule_labels(result, rules, [&](const sq::RuleLabel &label) {
    labels.emplace_back(label.row, label.name, label.path, label.line, label.column);
  });
  return labels;
}

TEST(NativePathRules, TraceUsesConsecutiveVisibleParentsAndTheirSelectedFanouts) {
  sq::Result result;
  result.builtin = sq::Builtin::trace;
  result.trace = true;
  result.columns = {"callee", "parameter", "path", "target_path", "hop", "call_line"};
  result.rows = {{"paint", "caption", "screen.py", "target.py", Int{3}, Int{21}},
                 {"bridge", "name", "app.py", {}, Int{1}, Int{4}},
                 {"format", "text", "format.py", {}, Int{2}, Int{9}},
                 {"preview", "text", "format.py", {}, Int{2}, Int{10}},
                 {"bridge", "name", "app.py", {}, Int{1}, Int{5}},
                 {"paint", "caption", "screen.py", "target.py", Int{3}, Int{22}},
                 {"paint", "caption", "screen.py", "target.py", Int{3}, Int{23}},
                 {"preview", "text", "format.py", {}, Int{2}, Int{11}},
                 {"format", "text", "format.py", {}, Int{2}, Int{9}},
                 {"preview", "text", "format.py", {}, Int{2}, Int{10}},
                 {"preview", "text", "format.py", {}, Int{2}, Int{11}}};
  result.trace_rows = {{1, 1, 1, 8, "11/21/31", ""}, {1, 1, 1, 4, "11", ""},
                       {1, 1, 1, 4, "11/21", ""},    {1, 1, 1, 4, "11/22", ""},
                       {1, 1, 1, 4, "12", ""},       {1, 1, 1, 8, "12/21/31", ""},
                       {2, 1, 1, 8, "11/21/31", ""}, {1, 1, 1, 4, "11/23", ""},
                       {2, 1, 1, 4, "11/21", ""},    {2, 1, 1, 4, "11/22", ""},
                       {2, 1, 1, 4, "11/23", ""}};
  const auto rules = sq::parse_rules(R"(
RULE 'before' WHEN PATH = 'screen.py' AND CALLEE = 'paint' AND INPUT = 'caption' EMIT 'Before';
RULE 'connected' WHEN BUILTIN = 'TRACE' AND CALLEE = 'bridge' AND PATH = 'app.py' AND FANOUT = 2
  THEN CALLEE = 'format' AND FANOUT = 3
  THEN CALLEE = 'paint' AND PATH = 'screen.py' AND CROSSES_MODULE = TRUE AND FANOUT = 1
  EMIT 'Connected';
RULE 'skipped' WHEN BUILTIN = 'TRACE' AND CALLEE = 'bridge' THEN CALLEE = 'paint' EMIT 'Skipped';
RULE 'sibling' WHEN BUILTIN = 'TRACE' AND CALLEE = 'preview' THEN CALLEE = 'format' EMIT 'Sibling';
RULE 'target' WHEN BUILTIN = 'TRACE' AND PATH = 'target.py' EMIT 'Target';
RULE 'after' WHEN HOP = 3 AND CALLEE = 'paint' EMIT 'After';
)", "navigation.sq");
  const std::vector<LocatedLabel> expected{{0, "before", "screen.py", 21, 8},
                                           {0, "connected", "screen.py", 21, 8},
                                           {0, "after", "screen.py", 21, 8},
                                           {5, "before", "screen.py", 22, 8},
                                           {5, "after", "screen.py", 22, 8},
                                           {6, "before", "screen.py", 23, 8},
                                           {6, "after", "screen.py", 23, 8}};
  EXPECT_EQ(collect(result, rules), expected);

  std::ostringstream output;
  sq::print_tree(output, result, rules);
  const auto tree = output.str();
  const auto label = tree.find("label [connected] Connected");
  ASSERT_NE(label, std::string::npos);
  EXPECT_EQ(tree.find("label [connected] Connected", label + 1), std::string::npos);
  EXPECT_LT(tree.find("label [before] Before"), label);
  EXPECT_LT(label, tree.find("label [after] After"));
  EXPECT_EQ(tree.find("label [skipped]"), std::string::npos);
  EXPECT_EQ(tree.find("label [sibling]"), std::string::npos);
}

TEST(NativePathRules, LifecycleFollowsTypedEdgesAndEndsAtCycles) {
  sq::Result result;
  result.builtin = sq::Builtin::lifecycle;
  result.columns = {"id", "parent", "via", "status", "kind", "symbol", "path", "line", "column"};
  result.rows = {{Int{200}, Int{90}, "use", "terminal", "call", "name", "app.py", Int{8}, Int{2}},
                 {Int{90}, Int{55}, "assign", "middle", "binding", "name", "app.py", Int{5}, Int{2}},
                 {Int{90}, Int{0}, "assign", "middle", "binding", "name", "app.py", Int{5}, Int{2}},
                 {Int{0}, {}, "source", "start", "parameter", "name", "app.py", Int{1}, Int{4}},
                 {Int{55}, {}, "source", "start", "binding", "name", "app.py", Int{2}, Int{4}},
                 {Int{300}, Int{90}, "cycle", "terminal", "call", "name", "cycle.py", Int{3}, Int{2}},
                 {Int{600}, Int{300}, "return", "done", "return", "name", "app.py", Int{9}, Int{2}},
                 {Int{400}, "0", "assign", "middle", "binding", "name", "app.py", Int{5}, Int{2}},
                 {Int{401}, Int{400}, "use", "terminal", "call", "name", "app.py", Int{8}, Int{2}},
                 {Int{402}, {}, "assign", "middle", "binding", "name", "app.py", Int{5}, Int{2}},
                 {Int{403}, Int{402}, "use", "terminal", "call", "name", "app.py", Int{8}, Int{2}},
                 {Int{404}, Int{90}, "use", "middle", "call", "name", "app.py", Int{5}, Int{2}},
                 {Int{405}, Int{404}, "use", "terminal", "call", "name", "app.py", Int{8}, Int{2}},
                 {Int{500}, Int{200}, "return", "done", "return", "name", "app.py", Int{9}, Int{2}},
                 {Int{200}, Int{55}, "use", "terminal", "call", "name", "app.py", Int{8}, Int{2}},
                 {Int{90}, Int{0}, "alias", "middle", "binding", "name", "app.py", Int{5}, Int{2}}};
  const auto rules = sq::parse_rules(R"(
RULE 'hop' WHEN BUILTIN = 'LIFECYCLE' AND KIND = 'parameter' THEN STATUS = 'middle' EMIT 'Hop';
RULE 'ending' WHEN BUILTIN = 'LIFECYCLE' AND KIND = 'parameter'
  THEN STATUS = 'middle' THEN STATUS = 'terminal' EMIT 'Ending';
RULE 'cycle-input' WHEN BUILTIN = 'LIFECYCLE' AND PATH = 'cycle.py' THEN STATUS = 'done' EMIT 'No';
RULE 'cycle-through' WHEN BUILTIN = 'LIFECYCLE' AND KIND = 'parameter'
  THEN STATUS = 'middle' THEN STATUS = 'terminal' THEN STATUS = 'done' EMIT 'Done';
RULE 'terminal' WHEN STATUS = 'terminal' AND PATH = 'cycle.py' EMIT 'Cycle';
RULE 'input' WHEN BUILTIN = 'LIFECYCLE' AND INPUT = 'name' EMIT 'Input';
)", "navigation.sq");
  const std::vector<LocatedLabel> expected{{0, "ending", "app.py", 8, 2},
                                           {2, "hop", "app.py", 5, 2},
                                           {3, "input", "app.py", 1, 4},
                                           {5, "ending", "cycle.py", 3, 2},
                                           {5, "terminal", "cycle.py", 3, 2},
                                           {13, "cycle-through", "app.py", 9, 2},
                                           {15, "hop", "app.py", 5, 2}};
  EXPECT_EQ(collect(result, rules), expected);
}

TEST(NativePathRules, LocateUsesTheParameterAndOtherRowsRequireAnInput) {
  sq::Result result;
  result.builtin = sq::Builtin::locate;
  result.columns = {"path", "line", "column", "parameter", "callee"};
  result.rows = {{"app.py", Int{2}, Int{9}, "name", "send"},
                 {"app.py", Int{3}, Int{9}, "Name", "send"},
                 {"other.py", Int{2}, Int{9}, "name", "send"},
                 {"app.py", Int{3}, Int{9}, {}, "send"}};
  const auto rules = sq::parse_rules("RULE 'input' WHEN INPUT = 'name' AND PATH = 'app.py' EMIT 'Use';",
                                     "navigation.sq");
  const std::vector<LocatedLabel> expected{{0, "input", "app.py", 2, 9}};
  EXPECT_EQ(collect(result, rules), expected);
  result.builtin = sq::Builtin::calls_to;
  EXPECT_TRUE(collect(result, rules).empty());
}
} // namespace
