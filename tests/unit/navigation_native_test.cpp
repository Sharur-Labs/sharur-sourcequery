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
  EXPECT_EQ(engine.query("CALL TO 'draw' FILE 'renderer''s.js';").rows, incoming.rows);
  EXPECT_EQ(engine.query("call from 'greet';").rows, outgoing.rows);
  EXPECT_FALSE(outgoing.cross_trace);
}

TEST(NativeNavigation, ListsFilesAndFunctionSignaturesInSourceOrder) {
  QueryEngine engine({sq::parse_file("z.py", "def browse(label):\n    publish(label)\n", "python"),
                      sq::parse_file("app/main's.js", "function greet(zeta, alpha) {}\n"
                                                     "function stop() {} function start() {}\n",
                                     "javascript"),
                      sq::parse_file("app/config.js", "const active = true;\n", "javascript")});

  const Names columns{"path", "language", "line", "column", "function_name", "parameters"};
  const Rows expected{
      {"app/config.js", "javascript", std::monostate{}, std::monostate{}, std::monostate{},
       std::monostate{}},
      {"app/main's.js", "javascript", Number{1}, Number{1}, "greet", "(zeta, alpha)"},
      {"app/main's.js", "javascript", Number{2}, Number{1}, "stop", "()"},
      {"app/main's.js", "javascript", Number{2}, Number{20}, "start", "()"},
      {"z.py", "python", Number{1}, Number{1}, "browse", "(label)"}};
  const auto result = engine.query("overview; -- end");
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_EQ(engine.query("OVERVIEW LANGUAGE 'python';").rows, Rows{expected.back()});
  EXPECT_EQ(engine.query("OVERVIEW FILE 'app/main''s.js' LIMIT 1 OFFSET 1;").rows, Rows{expected[2]});
  EXPECT_EQ(engine.query("OVERVIEW LANGUAGE :lang FILE :file LIMIT 1 OFFSET 2;",
                         {{"lang", "javascript"}, {"file", "app/main's.js"}}).rows,
            Rows{expected[3]});
  EXPECT_TRUE(engine.query("OVERVIEW LANGUAGE 'python' FILE 'app/config.js'").rows.empty());
  EXPECT_TRUE(engine.query("OVERVIEW LIMIT 0 OFFSET 4").rows.empty());
  EXPECT_TRUE(engine.query("OVERVIEW LIMIT 1 OFFSET 5").rows.empty());
  EXPECT_TRUE(QueryEngine({}).query("OVERVIEW").rows.empty());
}

TEST(NativeNavigation, PagesBeyondTheResultCap) {
  std::string source;
  for (int index = 1; index <= 1'005; ++index) {
    source += "function read" + std::to_string(index) + "(value) {}\n";
  }
  QueryEngine engine({sq::parse_file("many.js", source, "javascript")});
  const auto capped = engine.query("OVERVIEW");
  const auto first = engine.query("OVERVIEW LIMIT 1000");
  const auto next = engine.query("OVERVIEW LIMIT 1000 OFFSET 1000");
  EXPECT_TRUE(capped.truncated);
  EXPECT_FALSE(first.truncated);
  EXPECT_FALSE(next.truncated);
  EXPECT_EQ(first.rows, capped.rows);
  ASSERT_EQ(first.rows.size(), 1'000U);
  ASSERT_EQ(next.rows.size(), 5U);
  EXPECT_EQ(first.rows.back()[4], sq::Value("read1000"));
  EXPECT_EQ(next.rows.front()[4], sq::Value("read1001"));
  EXPECT_EQ(next.rows.back()[4], sq::Value("read1005"));
}

TEST(NativeNavigation, CountsEachIndexedFileDefinitionAndCallOnce) {
  QueryEngine engine(
      {sq::parse_file("greetings.py", "def show():\n    print('Hello')\n", "python"),
       sq::parse_file("compose.js", "function greet() { draw(); draw('Hello'); }\n"
                                   "function display() {}\n",
                      "javascript"),
       {"partial.js", "javascript", {}, true, {}, {}}});

  const auto result = engine.query("overview summary; -- end");
  const Names columns{"language", "files", "definitions", "call_sites", "files_with_parse_errors"};
  const Rows expected{{std::string("javascript"), Number{2}, Number{2}, Number{2}, Number{1}},
                      {std::string("python"), Number{1}, Number{1}, Number{1}, Number{0}}};
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_TRUE(QueryEngine({}).query("OVERVIEW SUMMARY").rows.empty());
}

TEST(NativeNavigation, RejectsMalformedStatementsAndKeepsQuotedDataLiteral) {
  QueryEngine engine({});
  for (const auto *input : {"DEFINITIONS greet", "DEFINITIONS :missing", "CALLS 'draw'",
                            "CALLS TO 'draw' LIMIT -1", "CALLS FROM 'greet' LIMIT 1 FILE 'app.js'",
                            "CALLS TO 'draw' LIMIT 9223372036854775808", "OVERVIEW SUMMARY LIMIT 1",
                            "OVERVIEW FILE ''", "OVERVIEW LANGUAGE python", "OVERVIEW OFFSET 1",
                            "OVERVIEW LIMIT 1 OFFSET -1", "OVERVIEW LIMIT 1 OFFSET 9223372036854775808",
                            "OVERVIEW; SELECT 1", "DEFINITIONS 'greet' FILE 'unterminated"}) {
    SCOPED_TRACE(input);
    EXPECT_THROW(engine.query(input), QueryError);
  }
  EXPECT_THROW(engine.query("CALLS TO :name", {{"name", Number{1}}}), QueryError);
  EXPECT_THROW(engine.query("OVERVIEW FILE :path", {{"path", std::string("app.js\0extra", 12)}}),
               QueryError);
  EXPECT_THROW(engine.query("DEFINITIONS '" + std::string(100'000, 'a') + "'"), QueryError);
  EXPECT_TRUE(engine.query("CALLS TO 'draw''; SELECT 1; --';").rows.empty());
  EXPECT_TRUE(engine.query("OVERVIEW FILE 'app.js''; SELECT 1; --';").rows.empty());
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
