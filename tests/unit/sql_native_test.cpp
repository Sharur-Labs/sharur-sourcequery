#include "parser.hpp"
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
  const Argument first{"label", 1, 4, 13, 70, {"label"}};
  const Argument second{"label", 2, 4, 20, 77, {"label"}};
  const Function app{"present",
                     2,
                     1,
                     4,
                     {{"title", 1, 2, 13}},
                     {{"display", 4, 5, {first, second}}},
                     {{"label", {"title"}, 50, 0}},
                     true,
                     false,
                     false,
                     {},
                     {}};
  const Argument combined{"left + right", 1, 2, 11, 42, {"left", "right"}};
  const Function render{"display",
                        1,
                        1,
                        2,
                        {{"left", 1, 1, 13}, {"right", 2, 1, 19}},
                        {{"print", 2, 5, {combined}}},
                        {},
                        true,
                        false,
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
  EXPECT_FALSE(result.trace);
  EXPECT_TRUE(result.trace_rows.empty());
  EXPECT_NE(QueryEngine::schema().find("CREATE TABLE argument_links"), std::string::npos);
}

TEST(NativeSql, LocateReadsLargeArgumentsAndRestoresTheSqlValueLimit) {
  auto data = files();
  constexpr std::size_t length = 5 * 1024 * 1024;
  data.front().functions.front().calls.front().arguments.front().text.assign(length, 'x');
  QueryEngine engine(std::move(data));
  const auto result = engine.query("LOCATE 'app.py' LINE 4");
  ASSERT_EQ(result.rows.size(), 2U);
  EXPECT_FALSE(result.truncated);
  EXPECT_EQ(std::get<std::string>(result.rows.front().back()).size(), length);
  EXPECT_THROW(engine.query("SELECT zeroblob(5 * 1024 * 1024)"), QueryError);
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

TEST(NativeSql, TraceSupportsCaseCommentsBindingsAndFileSelection) {
  QueryEngine engine(files());
  const auto result = engine.query("-- sample\nTrAcE PARAMETER :name IN 'present' FILE 'app.py' /* "
                                   "exact */ TO 'display';",
                                   {{"name", std::string("title")}});

  ASSERT_EQ(result.rows.size(), 2U);
  EXPECT_EQ(std::get<std::int64_t>(result.rows[0][0]), 1);
  EXPECT_EQ(std::get<std::string>(result.rows[0][1]), "app.py");
  EXPECT_EQ(std::get<std::string>(result.rows[0][4]), "title");
  EXPECT_EQ(std::get<std::string>(result.rows[0][8]), "label");
  EXPECT_EQ(std::get<std::string>(result.rows[0][9]), "display");
  EXPECT_EQ(std::get<std::string>(result.rows[0][17]), "resolved");
  EXPECT_TRUE(result.trace);
  EXPECT_FALSE(result.truncated);
  ASSERT_EQ(result.trace_rows.size(), 2U);
  const auto &route = result.trace_rows.front();
  EXPECT_GT(route.origin_id, 0);
  EXPECT_EQ(route.origin_line, 2);
  EXPECT_EQ(route.origin_column, 1);
  EXPECT_EQ(route.call_column, 5);
  EXPECT_EQ(route.origin_parameter_line, 2);
  EXPECT_EQ(route.origin_parameter_column, 13);
  EXPECT_EQ(route.argument_line, 4);
  EXPECT_EQ(route.argument_column, 13);
  EXPECT_EQ(route.target_parameter_column, 13);
  EXPECT_EQ(route.argument_path.find('/'), std::string::npos);
  EXPECT_TRUE(route.parent_chain.empty());
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'title' FILE './app.py';").rows.empty());
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'title''; SELECT 1; --';").rows.empty());
}

TEST(NativeSql, TraceKeepsTheAssignmentSitesForTheSelectedAliasPath) {
  // Start beyond the one-byte coordinate range of the compact index encoding.
  const auto source = std::string(128, '\n') + R"py(def present(
    title,
):
    label = title
    first = label
    label = first
    display(
        label,
        label + title,
    )


def display(
  first,
    second,
):
    print(first, second)
)py";
  QueryEngine engine({sq::parse_file("app.py", source, "python")});
  const auto result = engine.query("TRACE PARAMETER 'title' IN 'present' TO 'display'");

  ASSERT_EQ(result.rows.size(), 2U);
  ASSERT_EQ(result.trace_rows.size(), 2U);
  EXPECT_EQ(result.columns.size(), 19U);
  EXPECT_EQ(std::get<std::string>(result.rows[0][8]), "label -> first -> label");
  EXPECT_EQ(std::get<std::int64_t>(result.rows[0][12]), 135);
  EXPECT_EQ(std::get<std::int64_t>(result.rows[0][16]), 142);
  const auto &aliased = result.trace_rows[0];
  EXPECT_EQ(aliased.origin_line, 129);
  EXPECT_EQ(aliased.origin_column, 1);
  EXPECT_EQ(aliased.origin_parameter_line, 130);
  EXPECT_EQ(aliased.origin_parameter_column, 5);
  EXPECT_EQ(aliased.call_column, 5);
  EXPECT_EQ(aliased.argument_line, 136);
  EXPECT_EQ(aliased.argument_column, 9);
  EXPECT_EQ(aliased.target_parameter_column, 3);
  ASSERT_EQ(aliased.alias_sites.size(), 3U);
  EXPECT_EQ(aliased.alias_sites[0].line, 132);
  EXPECT_EQ(aliased.alias_sites[1].line, 133);
  EXPECT_EQ(aliased.alias_sites[2].line, 134);
  for (const auto &site : aliased.alias_sites) {
    EXPECT_EQ(site.column, 5);
  }

  EXPECT_TRUE(std::get<std::string>(result.rows[1][8]).empty());
  EXPECT_EQ(std::get<std::int64_t>(result.rows[1][16]), 143);
  const auto &direct = result.trace_rows[1];
  EXPECT_EQ(direct.argument_line, 137);
  EXPECT_EQ(direct.argument_column, 9);
  EXPECT_EQ(direct.target_parameter_column, 5);
  EXPECT_TRUE(direct.alias_sites.empty());
}

TEST(NativeSql, TraceCallersUsesTheExactOriginAndExistingResolvedLinks) {
  QueryEngine engine({
      sq::parse_file("callers.py", R"py(from app import present
def show():
    present(
        "Hello",
        style="italic",
    )
    present(title="Again")
    missing(title="ignored")
)py", "python"),
      sq::parse_file("other.py", "def present(title):\n    print(title)\n", "python"),
      sq::parse_file("app.py", R"py(def present(title, style='plain'):
    if style:
        present(title)
    print(title)
)py", "python"),
  });
  const auto trace = engine.query("TRACE PARAMETER 'title' IN 'present' FILE 'app.py' TO 'print'");
  ASSERT_EQ(trace.rows.size(), 1U);
  ASSERT_EQ(trace.trace_rows.size(), 1U);
  const auto callers = engine.trace_callers(trace.trace_rows.front().origin_id);
  ASSERT_EQ(callers.size(), 3U);
  EXPECT_EQ(callers[0].function_name, "present");
  EXPECT_EQ(callers[0].path, "app.py");
  EXPECT_EQ(callers[0].argument_position, 1);
  EXPECT_EQ(callers[0].argument_preview, "title");
  EXPECT_EQ(callers[0].argument_line, 3);
  EXPECT_EQ(callers[0].argument_column, 17);
  EXPECT_EQ(callers[1].function_name, "show");
  EXPECT_EQ(callers[1].path, "callers.py");
  EXPECT_EQ(callers[1].argument_position, 1);
  EXPECT_EQ(callers[1].argument_preview, "\"Hello\"");
  EXPECT_EQ(callers[1].argument_line, 4);
  EXPECT_EQ(callers[1].argument_column, 9);
  EXPECT_EQ(callers[2].argument_preview, "title=\"Again\"");
  EXPECT_EQ(callers[2].argument_line, 7);

  const auto other = engine.query("TRACE PARAMETER 'title' IN 'present' FILE 'other.py'");
  ASSERT_EQ(other.trace_rows.size(), 1U);
  EXPECT_TRUE(engine.trace_callers(other.trace_rows.front().origin_id).empty());
}

TEST(NativeSql, TraceCallersKeepsEverySiteAndClipsArgumentPreviewsAtUtf8Boundaries) {
  std::string callers = "def present(title):\n    print(title)\n\ndef show():\n";
  for (int index = 0; index < 1'001; ++index) {
    callers += "    present('caption')\n";
  }
  const auto prefix = "'" + std::string(478, 'x');
  callers += "    present(" + prefix + "é" + std::string(1'000, 'y') + "')\n";
  auto file = sq::parse_file("app.py", callers, "python");
  file.functions.back().calls.front().arguments.front().text.clear();
  QueryEngine engine({std::move(file)});
  const auto trace = engine.query("TRACE PARAMETER 'title' IN 'present'");
  ASSERT_EQ(trace.trace_rows.size(), 1U);
  const auto sites = engine.trace_callers(trace.trace_rows.front().origin_id);
  ASSERT_EQ(sites.size(), 1'002U);
  EXPECT_TRUE(sites.front().argument_preview.empty());
  EXPECT_EQ(sites[1].argument_preview, "'caption'");
  EXPECT_EQ(sites.back().argument_preview, prefix + "…");
  EXPECT_EQ(sites.back().argument_line, 1'006);
  EXPECT_EQ(sites.back().argument_column, 13);
}

TEST(NativeSql, CrossFileTraceKeepsDistinctBreadcrumbsForRepeatedArguments) {
  QueryEngine engine(files());
  const auto result = engine.query("TRACE PARAMETER 'title' FILE 'app.py' TO 'print';");

  ASSERT_EQ(result.rows.size(), 2U);
  EXPECT_EQ(std::get<std::int64_t>(result.rows[0][0]), 2);
  EXPECT_EQ(std::get<std::string>(result.rows[0][1]), "app.py");
  EXPECT_EQ(std::get<std::string>(result.rows[0][5]), "render.py");
  EXPECT_EQ(std::get<std::string>(result.rows[0].back()),
            "app.py:4:5[argument 1] -> render.py:2:5[argument 1]");
  EXPECT_EQ(std::get<std::string>(result.rows[1].back()),
            "app.py:4:5[argument 2] -> render.py:2:5[argument 1]");
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'title' FILE 'render.py';").rows.empty());
  EXPECT_TRUE(result.trace);
  ASSERT_EQ(result.trace_rows.size(), 2U);
  const auto roots = engine.query("TRACE PARAMETER 'title';");
  ASSERT_EQ(roots.trace_rows.size(), 4U);
  for (std::size_t index = 0; index < result.trace_rows.size(); ++index) {
    const auto &route = result.trace_rows[index];
    EXPECT_EQ(route.origin_id, roots.trace_rows[index].origin_id);
    EXPECT_EQ(route.origin_line, 2);
    EXPECT_EQ(route.origin_column, 1);
    EXPECT_EQ(route.call_column, 5);
    EXPECT_EQ(route.argument_line, 2);
    EXPECT_EQ(route.argument_column, 11);
    EXPECT_EQ(route.target_parameter_column, 0);
    EXPECT_TRUE(route.alias_sites.empty());
    EXPECT_EQ(route.argument_path.find(roots.trace_rows[index].argument_path + "/"), 0U);
    EXPECT_EQ(route.parent_chain, "display");
  }
  EXPECT_NE(result.trace_rows[0].argument_path, result.trace_rows[1].argument_path);
}

TEST(NativeSql, TraceMetadataKeepsAncestorsForDownstreamMatches) {
  auto sources = files();
  const auto long_alias = std::string(80, 'd');
  sources[0].functions[0].calls[0].callee = long_alias;
  sources[0].imports[0].local = long_alias;
  const Argument text{"text", 1, 4, 12, 73, {"text"}};
  sources[1].functions.push_back({"print",
                                  3,
                                  1,
                                  4,
                                  {{"text", 1, 3, 11}},
                                  {{"format", 4, 5, {text}}},
                                  {},
                                  true,
                                  false,
                                  false,
                                  {},
                                  {}});
  QueryEngine engine(sources);
  const auto result = engine.query("TRACE PARAMETER 'title' TO 'format';");

  ASSERT_EQ(result.rows.size(), 2U);
  ASSERT_EQ(result.trace_rows.size(), 2U);
  EXPECT_EQ(std::get<std::int64_t>(result.rows[0][0]), 3);
  EXPECT_EQ(result.trace_rows[0].parent_chain, std::string(59, 'd') + "… → print");
  EXPECT_NE(result.trace_rows[0].argument_path, result.trace_rows[1].argument_path);
  const auto unfiltered = engine.query("TRACE PARAMETER 'title';");
  ASSERT_EQ(unfiltered.rows.size(), 6U);
  EXPECT_EQ(std::get<std::string>(unfiltered.rows[0][9]), long_alias);
}

TEST(NativeSql, DeepTraceStopsAtCycleAndContinuesOnOtherBranches) {
  constexpr int length = 128;
  std::string source;
  for (int index = 0; index < length; ++index) {
    source += "def f" + std::to_string(index) + "(x):\n    f" +
              std::to_string((index + 1) % length) + "(x)\n";
  }
  source += "    finish(x)\n\ndef finish(message):\n    pass\n"
            "\ndef unrelated(x):\n    preview(x)\n";
  std::string path;
  for (int directory = 0; directory < 5; ++directory) {
    path += std::string(240, 'a') + '/';
  }
  path += "browse.py";
  QueryEngine engine({sq::parse_file(path, source, "python")});

  const auto result = engine.query("TRACE PARAMETER 'x' IN 'f0';");
  ASSERT_EQ(result.rows.size(), length + 1U);
  ASSERT_EQ(result.trace_rows.size(), result.rows.size());
  EXPECT_EQ(std::get<std::int64_t>(result.rows[length - 1][0]), length);
  EXPECT_EQ(std::get<std::string>(result.rows[length - 1][17]), "cycle");
  EXPECT_EQ(std::get<std::string>(result.rows[length][17]), "terminal");
  std::size_t breadcrumb_bytes = 0;
  for (const auto &row : result.rows) {
    breadcrumb_bytes += std::get<std::string>(row.back()).size();
  }
  EXPECT_GT(breadcrumb_bytes, 8U * 1024 * 1024);
  EXPECT_FALSE(result.truncated);

  const auto filtered = engine.query("TRACE PARAMETER 'x' IN 'f0' TO 'finish';");
  ASSERT_EQ(filtered.rows.size(), 1U);
  EXPECT_EQ(filtered.rows.front(), result.rows.back());
  EXPECT_EQ(filtered.trace_rows.front().argument_path, result.trace_rows.back().argument_path);

  const auto cycle = engine.query("TRACE PARAMETER 'x' IN 'f0' FILE :origin TO 'f0';",
                                  {{"origin", path}});
  ASSERT_EQ(cycle.rows.size(), 1U);
  EXPECT_EQ(cycle.rows.front(), result.rows[length - 1]);
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' IN 'f0' TO 'preview';").rows.empty());
  EXPECT_THROW(engine.query("SELECT zeroblob(5 * 1024 * 1024);"), QueryError);
}

TEST(NativeSql, ScopedTracePrunesBranchingPathsWithoutTheSelectedCallee) {
  std::string source = R"py(from screen import forward

def browse(label):
    branch0(label)
    forward(label, label)
)py";
  constexpr int layers = 20;
  for (int index = 0; index < layers; ++index) {
    const auto next = "branch" + std::to_string(index + 1) + "(text)\n";
    source += "\ndef branch" + std::to_string(index) + "(text):\n    " + next + "    " + next;
  }
  const auto screen = R"py(def forward(title, subtitle):
    show(title + subtitle)
)py";
  QueryEngine engine({sq::parse_file("app.py", source, "python"),
                      sq::parse_file("screen.py", screen, "python"),
                      sq::parse_file("other.py", "def browse(label):\n    show(label)\n"
                                                "    preview(label)\n", "python")});

  const auto scoped = engine.query("TRACE PARAMETER 'label' FILE 'app.py' TO 'show';");
  ASSERT_EQ(scoped.rows.size(), 2U);
  ASSERT_EQ(scoped.trace_rows.size(), 2U);
  EXPECT_NE(scoped.trace_rows[0].argument_path, scoped.trace_rows[1].argument_path);
  for (const auto &row : scoped.rows) {
    EXPECT_EQ(std::get<std::int64_t>(row[0]), 2);
    EXPECT_EQ(std::get<std::string>(row[1]), "app.py");
    EXPECT_EQ(std::get<std::string>(row[5]), "screen.py");
  }
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'label' IN 'browse' FILE 'app.py' TO 'preview';")
                  .rows.empty());
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'label' FILE 'missing.py' TO 'show';").rows.empty());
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

  const auto result = engine.query("TRACE PARAMETER 'title' IN 'present' TO 'print';");
  EXPECT_EQ(result.rows.size(), 6'002U);
  EXPECT_EQ(result.trace_rows.size(), result.rows.size());
  EXPECT_FALSE(result.truncated);

  const auto sql = engine.query("SELECT path FROM flows WHERE parameter = 'title' LIMIT 10;");
  EXPECT_EQ(sql.rows.size(), 10U);
  EXPECT_FALSE(sql.truncated);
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
           "TRACE PARAMETER 'title' DEPTH 1",
           "TRACE PARAMETER 'title' LIMIT 1",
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

TEST(NativeSql, LocatesContainingFunctionsAndExplicitCallsWithArguments) {
  const std::string path = "src/layout's.py";
  const Function outer{"outer", 1, 1, 6, {}, {}, {}, true, false, false, {}, {}};
  const Argument first{"title", 1, 4, 14, 42, {"title"}};
  const Argument second{"subtitle", 2, 4, 21, 49, {"subtitle"}};
  const Function inner{
      "inner", 2,     5,     4,  {}, {{"draw", 4, 9, {first, second}}, {"finish", 4, 32, {}}},
      {},      false, false, false, {}, {}};
  QueryEngine engine({{path, "python", {outer, inner}, false, {}, {}}});
  const auto result = engine.query("/* exact location */ LOCATE 'src/layout''s.py' LiNe 4;");

  const Names columns{"path",   "function_name", "start_line",  "start_column",      "end_line",
                      "callee", "call_line",     "call_column", "argument_position", "argument"};
  const Value missing = std::monostate{};
  const Rows expected{
      {path, std::string("outer"), std::int64_t{1}, std::int64_t{1}, std::int64_t{6}, missing,
       missing, missing, missing, missing},
      {path, std::string("inner"), std::int64_t{2}, std::int64_t{5}, std::int64_t{4},
       std::string("draw"), std::int64_t{4}, std::int64_t{9}, std::int64_t{1},
       std::string("title")},
      {path, std::string("inner"), std::int64_t{2}, std::int64_t{5}, std::int64_t{4},
       std::string("draw"), std::int64_t{4}, std::int64_t{9}, std::int64_t{2},
       std::string("subtitle")},
      {path, std::string("inner"), std::int64_t{2}, std::int64_t{5}, std::int64_t{4},
       std::string("finish"), std::int64_t{4}, std::int64_t{32}, missing, missing},
  };
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_FALSE(result.trace);

  const auto bound = engine.query("LOCATE :path LINE 4", {{"path", path}});
  EXPECT_EQ(bound.rows, expected);
  EXPECT_TRUE(engine.query("LOCATE 'src/layout''s.py' LINE 7").rows.empty());
  EXPECT_TRUE(engine.query("LOCATE './src/layout''s.py' LINE 4").rows.empty());
}

TEST(NativeSql, RejectsMalformedLocateCommandsAndMissingBindings) {
  QueryEngine engine(files());
  for (const auto *sql : {
           "LOCATE 'app.py' LINE",
           "LOCATE app.py LINE 4",
           "LOCATE ''",
           "LOCATE ':'",
           "LOCATE 'param' EXTRA",
           "LOCATE 'param'; SELECT 1;",
           "LOCATE :missing",
           "LOCATE '' LINE 7",
           "LOCATE 'app.py' LINE 0",
           "LOCATE 'app.py' LINE -1",
           "LOCATE 'app.py' LINE 4.5",
           "LOCATE 'app.py' LINE 9223372036854775808",
           "LOCATE 'app.py' LINE 4; SELECT 1;",
           "LOCATE :missing LINE 4",
       }) {
    SCOPED_TRACE(sql);
    EXPECT_THROW(engine.query(sql), QueryError);
  }
  EXPECT_THROW(engine.query("LOCATE :path LINE 4", {{"path", std::int64_t{4}}}), QueryError);
  EXPECT_THROW(engine.query("LOCATE :path LINE 4", {{"path", std::string("app.py\0extra", 12)}}),
               QueryError);
  EXPECT_TRUE(engine.query("LOCATE 'missing.py' LINE 4").rows.empty());
  EXPECT_EQ(engine.query("LOCATE 'app.py' LINE 4").rows.size(), 2U);
}
} // namespace
