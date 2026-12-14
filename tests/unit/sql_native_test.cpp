#include "sql.hpp"

#include <gtest/gtest.h>

namespace {
using sq::Argument;
using sq::Blob;
using sq::Function;
using sq::Names;
using sq::QueryEngine;
using sq::QueryError;
using sq::SourceFile;
using sq::Value;
using Rows = std::vector<std::vector<Value>>;

std::vector<SourceFile> files() {
  const Argument first{"label", 1, 4, 13, 70, {"label"}, "positional", {}};
  const Argument second{"label", 2, 4, 20, 77, {"label"}, "positional", {}};
  const Function app{"present",
                     2,
                     1,
                     4,
                     {{"title", 1, 2, 13}},
                     {{"display", 4, 5, {first, second}}},
                     {{"label", {"title"}, 50, 0}},
                     true,
                     false,
                     {},
                     {}};
  const Argument combined{"left + right", 1, 2, 11, 42, {"left", "right"}, "positional", {}};
  const Function render{"display",
                        1,
                        1,
                        2,
                        {{"left", 1, 1, 13}, {"right", 2, 1, 19}},
                        {{"print", 2, 5, {combined}}},
                        {},
                        true,
                        false,
                        {},
                        {}};
  return {{"app.py", "python", {app}, false, {{"display", "render", "display"}}, {}},
          {"render.py", "python", {render}, false, {}, {}}};
}

TEST(NativeSql, GetsIndexedDefinitionsCallsAndLinks) {
  QueryEngine engine(files());
  const auto result = engine.query(R"sql(
SELECT origin.path, calls.callee, arguments.position, target.name, argument_links.status
FROM arguments
JOIN calls ON calls.id = arguments.call_id
JOIN functions ON functions.id = calls.function_id
JOIN files AS origin ON origin.id = functions.file_id
JOIN argument_links ON argument_links.argument_id = arguments.id
JOIN parameters AS target ON target.id = argument_links.target_parameter_id
WHERE calls.callee = :callee
ORDER BY arguments.position;
)sql",
                                   {{"callee", std::string("display")}});

  const Rows expected{{std::string("app.py"), std::string("display"), std::int64_t{1},
                       std::string("left"), std::string("resolved")},
                      {std::string("app.py"), std::string("display"), std::int64_t{2},
                       std::string("right"), std::string("resolved")}};
  EXPECT_EQ(result.rows, expected);
  EXPECT_FALSE(result.cross_trace);
  EXPECT_NE(QueryEngine::schema().find("CREATE TABLE argument_links"), std::string::npos);
}

TEST(NativeSql, PreservesSqlValuesAndNamedBindingTypes) {
  QueryEngine engine({});
  const std::string text("a\0b", 3);
  const Blob blob{0, 255};
  const auto result =
      engine.query("SELECT :text, $blob, @value, 1.25, NULL, :empty; -- trailing comment",
                   {{"text", text}, {"blob", blob}, {"value", std::int64_t{7}}, {"empty", Blob{}}});

  const Rows expected{{text, blob, std::int64_t{7}, 1.25, std::monostate{}, Blob{}}};
  EXPECT_EQ(result.rows, expected);
  EXPECT_FALSE(result.truncated);
}

TEST(NativeSql, LocalTraceSupportsCaseCommentsBindingsAndFileSelection) {
  QueryEngine engine(files());
  const auto result = engine.query("-- sample\nTrAcE PARAMETER :name IN 'present' FILE 'app.py' /* "
                                   "exact */ TO 'display' LIMIT 1;",
                                   {{"name", std::string("title")}});

  const Names columns{"path",   "function_name",     "parameter", "via",
                      "callee", "argument_position", "argument",  "call_line"};
  const Rows expected{{std::string("app.py"), std::string("present"), std::string("title"),
                       std::string("label"), std::string("display"), std::int64_t{1},
                       std::string("label"), std::int64_t{4}}};
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_FALSE(result.cross_trace);
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'title' FILE './app.py';").rows.empty());
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'title''; SELECT 1; --';").rows.empty());
}

TEST(NativeSql, CrossFileTraceKeepsDistinctBreadcrumbsForRepeatedArguments) {
  QueryEngine engine(files());
  const auto result = engine.query("TRACE PARAMETER 'title' FILE 'app.py' TO 'print' DEPTH 2;");

  EXPECT_TRUE(result.cross_trace);
  ASSERT_EQ(result.rows.size(), 2U);
  EXPECT_EQ(std::get<std::int64_t>(result.rows[0][0]), 2);
  EXPECT_EQ(std::get<std::string>(result.rows[0][1]), "app.py");
  EXPECT_EQ(std::get<std::string>(result.rows[0][5]), "render.py");
  EXPECT_EQ(std::get<std::string>(result.rows[0].back()),
            "app.py:4:5[argument 1] -> render.py:2:5[argument 1]");
  EXPECT_EQ(std::get<std::string>(result.rows[1].back()),
            "app.py:4:5[argument 2] -> render.py:2:5[argument 1]");
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'title' FILE 'render.py' DEPTH 2;").rows.empty());

  const auto bounded = engine.query("TRACE PARAMETER 'title' DEPTH 1 LIMIT 1;");
  ASSERT_EQ(bounded.rows.size(), 1U);
  EXPECT_EQ(std::get<std::string>(bounded.rows[0][17]), "depth_limit");
  EXPECT_FALSE(bounded.truncated);
}

TEST(NativeSql, CrossTraceUsesIndexedLookupsForManyOrigins) {
  auto sources = files();
  const auto origin = sources.front();
  for (int index = 0; index < 3'000; ++index) {
    auto copy = origin;
    copy.path = "origin" + std::to_string(index) + ".py";
    sources.push_back(std::move(copy));
  }
  QueryEngine engine(sources);

  const auto result =
      engine.query("TRACE PARAMETER 'title' IN 'present' TO 'print' DEPTH 4 LIMIT 10;");
  EXPECT_EQ(result.rows.size(), 10U);
  EXPECT_FALSE(result.truncated);
}

TEST(NativeSql, RejectsWritesBindingErrorsAndMultipleStatementsAndRecovers) {
  QueryEngine engine(files());
  for (const auto *sql : {
           "DELETE FROM files",
           "WITH x(n) AS (VALUES (1)) DELETE FROM files RETURNING path",
           "PRAGMA query_only = OFF",
           "ATTACH DATABASE ':memory:' AS extra",
           "SELECT load_extension('unused')",
           "SELECT 1; SELECT 2;",
           "SELECT :missing",
           "SELECT ?",
           "TRACE PARAMETER :missing",
           "TRACE PARAMETER 'title' DEPTH 0",
           "TRACE PARAMETER 'title' DEPTH 17",
           "TRACE PARAMETER 'title' DEPTH -1",
           "TRACE PARAMETER 'title' LIMIT 1 DEPTH 2",
           "TRACE PARAMETER 'title' LIMIT 9223372036854775808",
       }) {
    SCOPED_TRACE(sql);
    EXPECT_THROW(engine.query(sql), QueryError);
  }
  const Rows expected{{std::int64_t{2}}};
  EXPECT_EQ(engine.query("SELECT count(*) FROM files;").rows, expected);
}

TEST(NativeSql, CapsResultRowsAndPreservesEngineAfterExecutionBudget) {
  QueryEngine engine({});
  const auto result = engine.query(R"sql(
WITH RECURSIVE numbers(n) AS (VALUES (1) UNION ALL SELECT n + 1 FROM numbers WHERE n < 1001)
SELECT n FROM numbers;
)sql");
  EXPECT_EQ(result.rows.size(), 1'000U);
  EXPECT_TRUE(result.truncated);
  EXPECT_THROW(engine.query(R"sql(
WITH RECURSIVE numbers(n) AS (VALUES (1) UNION ALL SELECT n + 1 FROM numbers)
SELECT max(n) FROM numbers;
)sql"),
               QueryError);
  const Rows expected{{std::int64_t{1}}};
  EXPECT_EQ(engine.query("SELECT 1;").rows, expected);
}

TEST(NativeSql, SkipsAnOversizedRowAndKeepsEarlierRows) {
  QueryEngine engine({});
  const auto result = engine.query(R"sql(
SELECT X'01', X'02', X'03'
UNION ALL
SELECT zeroblob(3100000), zeroblob(3100000), zeroblob(3100000);
)sql");

  const Rows expected{{Blob{1}, Blob{2}, Blob{3}}};
  EXPECT_EQ(result.rows, expected);
  EXPECT_TRUE(result.truncated);

  const auto next = engine.query("SELECT 'ready';");
  const Rows ready{{std::string("ready")}};
  EXPECT_EQ(next.rows, ready);
  EXPECT_FALSE(next.truncated);
}
} // namespace
