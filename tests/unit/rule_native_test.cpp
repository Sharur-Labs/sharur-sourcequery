#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

namespace {
using Int = std::int64_t;

TEST(NativeRule, CountsChildrenPerParentPathBeforeApplyingFilters) {
  sq::QueryEngine engine({sq::parse_file("x.js", R"(function greet(name) {
  preview(name);
  preview(name);
}
function preview(label) {
  card(label);
  footer(label);
})",
                                         "javascript")});
  const auto result =
      engine.query("RULE 'branch' WHEN HOP = 2 AND FANOUT >= 2 EMIT 'Review' "
                   "ON TRACE PARAMETER 'name' IN 'greet' FILE 'x.js' DEPTH 3;");
  EXPECT_EQ(result.columns,
            (sq::Names{"rule_id", "path", "line", "column", "snippet",
                       "message", "hop", "fanout", "breadcrumbs"}));
  ASSERT_EQ(result.rows.size(), 4U);
  EXPECT_FALSE(result.trace);
  EXPECT_EQ(result.rows[0],
            (std::vector<sq::Value>{
                "branch", "x.js", Int{6}, Int{8}, "label", "Review", Int{2},
                Int{2}, "x.js:2:3[argument 1] -> x.js:6:3[argument 1]"}));
  EXPECT_NE(result.rows[0].back(), result.rows[1].back());
  EXPECT_TRUE(engine
                  .query("RULE 'none' WHEN FANOUT >= 3 EMIT 'Review' ON TRACE "
                         "PARAMETER 'name' DEPTH 4")
                  .rows.empty());
}

TEST(NativeRule, KeepsBoundMessageUnicodeArgumentAndOriginalBytes) {
  sq::QueryEngine engine(
      {sq::parse_file("café.js",
                      "function render(name) {\r\n  /*é*/ show(\r\n    name "
                      "+\r\n    '!');\r\n}",
                      "javascript")});
  auto reader = engine.reader();
  const auto result = reader->query(
      "-- note\nRuLe :id WHEN FANOUT <= 1 AND HOP = 1 EMIT :msg ON TRACE "
      "PARAMETER :var DEPTH 1;",
      {{"id", "d'1"}, {"msg", "It's a test; 'ok'"}, {"var", "name"}});
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(
      result.rows.front(),
      (std::vector<sq::Value>{"d'1", "café.js", Int{3}, Int{5},
                              "name +\r\n    '!'", "It's a test; 'ok'", Int{1},
                              Int{1}, "café.js:2:10[argument 1]"}));
}

TEST(NativeRule, KeepsDistinctOriginGroupsAndHonorsExplicitDepth) {
  sq::QueryEngine engine(
      {sq::parse_file("a.js", "function a(x) { b(x); } function b(x) { a(x); }",
                      "javascript")});
  const auto result = engine.query("RULE 'cycle' WHEN FANOUT = 1 EMIT 'next' "
                                   "ON TRACE PARAMETER 'x' DEPTH 16");
  EXPECT_EQ(result.rows.size(), 4U);
  EXPECT_EQ(engine
                .query("RULE 'first' WHEN HOP >= 1 EMIT 'next' "
                       "ON TRACE PARAMETER 'x' DEPTH 1")
                .rows.size(),
            2U);
}

TEST(NativeRule, RejectsMalformedMetricsAndPartialTreeSelectors) {
  sq::QueryEngine engine({});
  for (const auto *condition :
       {"", "HOP", "HOP == 1", "HOP > 1", "HOP = 0", "HOP = 17", "WIDTH = 1",
        "HOP = 1 AND HOP = 2", "FANOUT = 1000001", "HOP = 1 OR FANOUT = 2"}) {
    EXPECT_THROW(engine.query(std::string("RULE 'x' WHEN ") + condition +
                              " EMIT 'y' ON TRACE PARAMETER 'n' DEPTH 2"),
                 sq::QueryError)
        << condition;
  }
  for (const auto *suffix : {"SELECT 1", "TRACE PARAMETER 'n'",
                             "TRACE PARAMETER 'n' DEPTH 2 LIMIT 1",
                             "TRACE PARAMETER 'n' TO 'call' DEPTH 2",
                             "TRACE PARAMETER 'n' DEPTH 2; SELECT 1"}) {
    EXPECT_THROW(
        engine.query(std::string("RULE 'x' WHEN HOP = 1 EMIT 'y' ON ") +
                     suffix),
        sq::QueryError)
        << suffix;
  }
  EXPECT_THROW(
      engine.query(
          "RULE '' WHEN HOP = 1 EMIT 'y' ON TRACE PARAMETER 'n' DEPTH 1"),
      sq::QueryError);
  EXPECT_THROW(
      engine.query(
          "RULE 'x' WHEN HOP = 1 EMIT :m ON TRACE PARAMETER 'n' DEPTH 1",
          {{"m", std::string(1025, 'x')}}),
      sq::QueryError);
}

TEST(NativeRule, PreservesTruncationAndCountsAcrossTheResultCap) {
  std::string text = "function greet(name) {";
  for (int index = 0; index < 1001; ++index)
    text += "show(name);";
  text += "}";
  sq::QueryEngine engine({sq::parse_file("wide.js", text, "javascript")});
  const auto result =
      engine.query("RULE 'wide' WHEN FANOUT = 1001 EMIT 'Check' "
                   "ON TRACE PARAMETER 'name' DEPTH 1");
  EXPECT_TRUE(result.truncated);
  EXPECT_EQ(result.rows.size(), 1000U);
}
} // namespace
