#include "parser.hpp"
#include "sql.hpp"
#include "tree.hpp"

#include <gtest/gtest.h>

namespace {
TEST(RustArithmetic, LabelsOnlyBinaryOperatorsAndMatchingMethodFamilies) {
  const auto source = R"(fn demo(x: i32, y: &i32) {
  let a = -x + *y - x * x;
  let b = x.checked_add(x);
  let c = x.saturating_sub(x);
  let d = x.wrapping_mul(x);
  let e = x / x;
  checked_add(x, x);
  x.unchecked_add(x);
})";
  sq::QueryEngine engine({sq::parse_file("math.rs", source, "rust"),
                          sq::parse_file("other.rs", "fn other() { 1 + 2; }", "rust")});
  const auto rules = sq::parse_rules(R"(
RULE 'plus' WHEN ARITHMETIC = 'operator' AND OPERATION = '+' EMIT 'Addition';
RULE 'minus' WHEN ARITHMETIC = 'operator' AND OPERATION = '-' EMIT 'Subtraction';
RULE 'times' WHEN ARITHMETIC = 'operator' AND OPERATION = '*' EMIT 'Multiplication';
RULE 'check' WHEN BUILTIN = 'ARITHMETIC' AND ARITHMETIC = 'checked'
  AND OPERATION = 'checked_add' AND FUNCTION = 'demo' EMIT 'Checked';
RULE 'clamp' WHEN ARITHMETIC = 'saturating' AND OPERATION = 'saturating_sub' EMIT 'Clamped';
RULE 'wrap' WHEN ARITHMETIC = 'wrapping' AND OPERATION = 'wrapping_mul' EMIT 'Wrapped';
)", "math.sq");
  const auto result = engine.query("ARITHMETIC FILE :path", {{"path", "math.rs"}});
  ASSERT_EQ(result.rows.size(), 6U);
  sq::Names labels;
  sq::visit_rule_labels(result, rules, [&](const sq::RuleLabel &label) {
    EXPECT_EQ(label.path, "math.rs");
    labels.emplace_back(std::string(label.name) + "@" + std::to_string(label.line) + ":" +
                        std::to_string(label.column));
  });
  EXPECT_EQ(labels, (sq::Names{"plus@2:14", "minus@2:19", "times@2:23", "check@3:13",
                              "clamp@4:13", "wrap@5:13"}));
  EXPECT_EQ(engine.query("ARITHMETIC LIMIT 2").rows.size(), 2U);
  EXPECT_EQ(engine.query("ARITHMETIC").rows.size(), 7U);
}
} // namespace
