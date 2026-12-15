#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

namespace {
using sq::Names;
using sq::QueryEngine;
using sq::QueryError;
using sq::Value;
using Rows = std::vector<std::vector<Value>>;
using Number = std::int64_t;

TEST(NativeNavigation, FindsDefinitionsAtDistinctLocations) {
  QueryEngine engine({sq::parse_file("preview.js", "function greet() {}\n", "javascript"),
                      sq::parse_file("compose.js", "\nfunction greet() {}\n", "javascript")});

  const auto result = engine.query("-- sample\nDeFiNiTiOnS :name; /* trailing */",
                                   {{"name", std::string("greet")}});
  const Names columns{"path", "line", "column", "end_line", "function_name"};
  const Rows expected{{std::string("compose.js"), Number{2}, Number{1}, Number{2},
                       std::string("greet")},
                      {std::string("preview.js"), Number{1}, Number{1}, Number{1},
                       std::string("greet")}};
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_TRUE(engine.query("DEFINITIONS 'Greet'").rows.empty());
  EXPECT_TRUE(engine.query("DEFINITIONS 'greet' FILE './compose.js'").rows.empty());
  EXPECT_TRUE(engine.query("DEFINITIONS 'greet' LIMIT 0").rows.empty());
  EXPECT_EQ(engine.query("DEFINITIONS 'greet' LIMIT 1").rows, Rows{expected.front()});
}

TEST(NativeNavigation, MatchesWrittenCallsOnceWithAnyArgumentCount) {
  QueryEngine engine({sq::parse_file("renderer's.js", "function greet() {\n"
                                                     "  draw(); draw('Hello', 'world');\n"
                                                     "  screen.draw('Hello');\n"
                                                     "}\n",
                                    "javascript")});

  const Names columns{"path", "line", "column", "caller", "callee"};
  const auto incoming = engine.query("CALLS TO 'draw' FILE 'renderer''s.js';");
  EXPECT_EQ(incoming.columns, columns);
  const Rows expected{{std::string("renderer's.js"), Number{2}, Number{3}, std::string("greet"),
                       std::string("draw")},
                      {std::string("renderer's.js"), Number{2}, Number{11}, std::string("greet"),
                       std::string("draw")}};
  EXPECT_EQ(incoming.rows, expected);

  const auto outgoing = engine.query("CALLS FROM 'greet';");
  EXPECT_EQ(outgoing.columns, columns);
  auto all_calls = expected;
  all_calls.push_back({std::string("renderer's.js"), Number{3}, Number{3}, std::string("greet"),
                       std::string("screen.draw")});
  EXPECT_EQ(outgoing.rows, all_calls);
  EXPECT_EQ(engine.query("CALLS TO 'screen.draw'").rows, Rows{all_calls.back()});
  EXPECT_FALSE(outgoing.cross_trace);
}

TEST(NativeNavigation, RebindsFileScopedCallsAfterLimitedAndEmptyResults) {
  QueryEngine engine(
      {sq::parse_file("a.js", "function alpha() { draw(); draw(); }", "javascript"),
       sq::parse_file("empty.js", "", "javascript"),
       sq::parse_file("b.js", "function beta() { draw(); }", "javascript")});

  const auto lookup = [&](const std::string &path, Number limit) {
    return engine.query("CALLS TO :callee FILE :path LIMIT " + std::to_string(limit),
                        {{"callee", std::string("draw")}, {"path", path}});
  };
  EXPECT_EQ(lookup("a.js", 1).rows.size(), 1U);
  EXPECT_TRUE(lookup("empty.js", 10).rows.empty());
  const auto result = lookup("b.js", 10);
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(result.rows.front().front(), Value{std::string("b.js")});
  EXPECT_EQ(lookup("a.js", 10).rows.size(), 2U);
}

TEST(NativeNavigation, CountsEachIndexedFileDefinitionAndCallOnce) {
  QueryEngine engine(
      {sq::parse_file("greetings.py", "def show():\n    print('Hello')\n", "python"),
       sq::parse_file("compose.js", "function greet() { draw(); draw('Hello'); }\n"
                                   "function display() {}\n",
                      "javascript"),
       {"partial.js", "javascript", {}, true, {}, {}}});

  const auto result = engine.query("overview; -- end");
  const Names columns{"language", "files", "definitions", "call_sites", "files_with_parse_errors"};
  const Rows expected{{std::string("javascript"), Number{2}, Number{2}, Number{2}, Number{1}},
                      {std::string("python"), Number{1}, Number{1}, Number{1}, Number{0}}};
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_TRUE(QueryEngine({}).query("OVERVIEW").rows.empty());
}

TEST(NativeNavigation, RejectsMalformedStatementsAndKeepsQuotedDataLiteral) {
  QueryEngine engine({});
  for (const auto *input : {"DEFINITIONS greet", "DEFINITIONS :missing", "CALLS 'draw'",
                            "CALLS TO 'draw' LIMIT -1", "CALLS FROM 'greet' LIMIT 1 FILE 'app.js'",
                            "CALLS TO 'draw' LIMIT 9223372036854775808", "OVERVIEW FILE 'app.js'",
                            "OVERVIEW; SELECT 1", "DEFINITIONS 'greet' FILE 'unterminated"}) {
    SCOPED_TRACE(input);
    EXPECT_THROW(engine.query(input), QueryError);
  }
  EXPECT_THROW(engine.query("CALLS TO :name", {{"name", Number{1}}}), QueryError);
  EXPECT_THROW(engine.query("DEFINITIONS '" + std::string(100'000, 'a') + "'"), QueryError);
  EXPECT_TRUE(engine.query("CALLS TO 'draw''; SELECT 1; --';").rows.empty());
  const Rows expected{{Number{1}}};
  EXPECT_EQ(engine.query("SELECT 1").rows, expected);
}

TEST(NativeNavigation, RejectsEmptyAndNullByteFilePaths) {
  QueryEngine engine({sq::parse_file("app.js", "function greet() { draw(); }", "javascript")});
  for (const std::string query : {"DEFINITIONS 'greet'", "CALLS TO 'draw'", "CALLS FROM 'greet'"}) {
    SCOPED_TRACE(query);
    EXPECT_THROW(engine.query(query + " FILE ''"), QueryError);
    EXPECT_THROW(engine.query(query + " FILE :path", {{"path", std::string("app.js\0extra", 12)}}),
                 QueryError);
    EXPECT_TRUE(engine.query(query + " FILE 'missing.js'").rows.empty());
    EXPECT_EQ(engine.query(query + " FILE 'app.js'").rows.size(), 1U);
  }
}
} // namespace
