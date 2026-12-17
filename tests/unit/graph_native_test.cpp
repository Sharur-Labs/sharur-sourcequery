#include "graph.hpp"
#include "graph_query.hpp"
#include "parser.hpp"
#include "sql.hpp"

#include <future>
#include <gtest/gtest.h>

namespace {
using Rows = std::vector<std::vector<sq::Value>>;

constexpr auto app_path = "app's.js";

sq::QueryEngine snapshot(sq::CallGraphIndex index = sq::CallGraphIndex::disabled) {
  return sq::QueryEngine({
      sq::parse_file("draft.py", "def show(name): pass\ndef broken(", "python"),
      sq::parse_file(app_path, R"(function entry(payload) {
  first();
  second();
  first();
  missingCall();
}
function first() { sink(); }
function second() { sink(); }
function sink() { entry(); }
)", "javascript")}, {}, index);
}

std::int64_t id_for(const Rows &functions, std::string_view name) {
  for (const auto &row : functions) {
    if (std::get<std::string>(row[3]) == name) {
      return std::get<std::int64_t>(row[0]);
    }
  }
  return 0;
}

TEST(NativeGraph, StandalonePagesMatchIndexedSnapshot) {
  const std::vector files{
      sq::parse_file("app.cpp", R"(struct Worker { void run(int v) {} };
Worker create() { return {}; }
void go(int v) { auto w = create(); w.run(v); missing(); }
)", "cpp"),
      sq::parse_file("other.js", "function again() { again(); again(); }", "javascript"),
      sq::parse_file("empty.py", "# no functions", "python")};
  sq::QueryEngine engine(files);
  const auto go = id_for(engine.query("GRAPH FUNCTIONS").rows, "go");
  ASSERT_GT(go, 0);
  const sq::Bindings bindings{{"id", go}, {"path", std::string("app.cpp")}};
  for (const auto *sql : {"GRAPH FILES", "GRAPH FUNCTIONS FILE :path LIMIT 2 JSON",
                          "GRAPH CALLS JSON", "GRAPH CALLS LIMIT 1 OFFSET 3 JSON",
                          "GRAPH CALLS FROM :id", "GRAPH CALLS TO :id",
                          "GRAPH CALLS AROUND :id HOPS 2"}) {
    SCOPED_TRACE(sql);
    const auto expected = engine.query(sql, bindings);
    const auto actual = sq::query_snapshot_graph(files, sql, bindings);
    EXPECT_EQ(actual.columns, expected.columns);
    EXPECT_EQ(actual.rows, expected.rows);
    EXPECT_EQ(actual.truncated, expected.truncated);
    EXPECT_EQ(actual.graph_offset, expected.graph_offset);
    EXPECT_EQ(actual.graph_json, expected.graph_json);
    EXPECT_EQ(actual.full_text, expected.full_text);
  }
  EXPECT_THROW((void)sq::query_snapshot_graph(files, "GRAPH CALLS FROM 999", {}),
               sq::QueryError);
  EXPECT_TRUE(sq::query_snapshot_graph({}, "GRAPH CALLS", {}).rows.empty());
}

TEST(NativeGraph, FilesAndFunctionsShareStableFileIds) {
  auto engine = snapshot();
  const auto result = engine.query("/* graph */ GrApH; -- default views files");
  EXPECT_EQ(result.columns, (sq::Names{"file_id", "path", "language", "functions", "calls",
                                       "has_errors"}));
  EXPECT_EQ(result.rows, engine.query("GRAPH FILES").rows);
  EXPECT_TRUE(result.full_text);
  EXPECT_FALSE(result.graph_json);
  ASSERT_EQ(result.rows.size(), 2U);

  const auto functions = engine.query("graph functions file 'app''s.js' json;");
  EXPECT_EQ(functions.columns,
            (sq::Names{"function_id", "file_id", "path", "name", "line", "column"}));
  EXPECT_TRUE(functions.graph_json);
  ASSERT_EQ(functions.rows.size(), 4U);
  EXPECT_EQ(functions.rows,
            engine.query("GRAPH FUNCTIONS FILE :path", {{"path", std::string(app_path)}}).rows);
  EXPECT_TRUE(engine.query("GRAPH FUNCTIONS FILE './app''s.js'").rows.empty());

  for (const auto &file : result.rows) {
    const auto &path = std::get<std::string>(file[1]);
    if (path == app_path) {
      EXPECT_EQ(std::get<std::string>(file[2]), "javascript");
      EXPECT_EQ(std::get<std::int64_t>(file[3]), 4);
      EXPECT_EQ(std::get<std::int64_t>(file[4]), 7);
      EXPECT_EQ(std::get<std::int64_t>(file[5]), 0);
      for (const auto &function : functions.rows) {
        EXPECT_EQ(function[1], file[0]);
        EXPECT_EQ(function[2], file[1]);
      }
    } else {
      EXPECT_EQ(path, "draft.py");
      EXPECT_EQ(std::get<std::int64_t>(file[5]), 1);
    }
  }
}

TEST(NativeGraph, TraversesCallsInBothDirectionsAndKeepsDistinctCallSites) {
  auto engine = snapshot();
  const auto functions = engine.query("GRAPH FUNCTIONS").rows;
  const auto entry = id_for(functions, "entry");
  const auto sink = id_for(functions, "sink");
  ASSERT_GT(entry, 0);
  ASSERT_GT(sink, 0);

  const sq::Bindings start{{"id", entry}, {"hops", std::int64_t{20}}};
  const auto direct = engine.query("GRAPH CALLS FROM :id", start);
  EXPECT_EQ(direct.columns, (sq::Names{"caller_id", "target_id", "callee", "path", "line", "column",
                                       "status", "hop"}));
  EXPECT_FALSE(direct.truncated);
  ASSERT_EQ(direct.rows.size(), 4U);
  EXPECT_EQ(std::get<std::string>(direct.rows[0][2]), "first");
  EXPECT_EQ(std::get<std::string>(direct.rows[2][2]), "first");
  EXPECT_NE(direct.rows[0][4], direct.rows[2][4]);
  EXPECT_EQ(direct.rows[0][1], direct.rows[2][1]);
  EXPECT_EQ(std::get<std::string>(direct.rows[3][2]), "missingCall");
  EXPECT_EQ(std::get<std::string>(direct.rows[3][6]), "unresolved");
  EXPECT_TRUE(std::holds_alternative<std::monostate>(direct.rows[3][1]));

  const auto reverse = engine.query("GRAPH CALLS TO :id HOPS 20", {{"id", sink}});
  ASSERT_EQ(reverse.rows.size(), 6U);
  const std::vector<std::int64_t> reverse_hops{1, 1, 2, 2, 2, 3};
  for (std::size_t index = 0; index < reverse.rows.size(); ++index) {
    EXPECT_EQ(std::get<std::int64_t>(reverse.rows[index][7]), reverse_hops[index]);
    EXPECT_FALSE(std::holds_alternative<std::monostate>(reverse.rows[index][1]));
  }

  const auto forward = engine.query("GRAPH CALLS FROM :id HOPS :hops", start);
  ASSERT_EQ(forward.rows.size(), 7U);
  EXPECT_EQ(direct.rows, Rows(forward.rows.begin(), forward.rows.begin() + 4));
  EXPECT_EQ(std::get<std::int64_t>(forward.rows[4][7]), 2);
  EXPECT_EQ(std::get<std::int64_t>(forward.rows[5][7]), 2);
  EXPECT_EQ(std::get<std::int64_t>(forward.rows[6][7]), 3);
  EXPECT_EQ(std::get<std::int64_t>(forward.rows[6][1]), entry);

  auto page = engine.query("GRAPH CALLS FROM :id HOPS :hops LIMIT :size OFFSET :offset JSON",
                           {{"id", entry}, {"hops", std::int64_t{20}}, {"size", std::int64_t{2}},
                            {"offset", std::int64_t{3}}});
  EXPECT_TRUE(page.truncated);
  EXPECT_TRUE(page.graph_json);
  EXPECT_EQ(page.graph_offset, 3U);
  EXPECT_EQ(page.rows, Rows(forward.rows.begin() + 3, forward.rows.begin() + 5));
}

TEST(NativeGraph, AroundKeepsDirectedSitesInTheWholeNeighborhood) {
  auto engine = snapshot();
  const auto functions = engine.query("GRAPH FUNCTIONS").rows;
  const auto first = id_for(functions, "first");
  const auto second = id_for(functions, "second");
  const auto isolated = id_for(functions, "show");
  ASSERT_GT(first, 0);
  ASSERT_GT(second, 0);
  ASSERT_GT(isolated, 0);
  const sq::Bindings focus{{"id", first}, {"hops", std::int64_t{2}}};
  const auto all = engine.query("GRAPH CALLS").rows;
  ASSERT_EQ(all.size(), 7U);

  // Both entry and sink are direct neighbors of first. The edge from sink
  // back to entry belongs to the neighborhood and closes the cycle.
  const auto direct = engine.query("GRAPH CALLS AROUND :id", focus);
  EXPECT_EQ(direct.rows, (Rows{all[0], all[2], all[3], all[4], all[6]}));

  // Reaching second requires changing direction. Keep both of its edges at
  // hop two and retain the original call-site order across pages.
  auto expanded = all;
  expanded[1][7] = std::int64_t{2};
  expanded[5][7] = std::int64_t{2};
  const auto around = engine.query("GRAPH CALLS AROUND :id HOPS :hops", focus);
  EXPECT_EQ(around.rows, expanded);
  const auto page = engine.query("GRAPH CALLS AROUND :id HOPS :hops LIMIT 2 OFFSET 2 JSON", focus);
  EXPECT_TRUE(page.truncated);
  EXPECT_EQ(page.graph_offset, 2U);
  EXPECT_EQ(page.rows, Rows(expanded.begin() + 2, expanded.begin() + 4));
  const auto last = engine.query("GRAPH CALLS AROUND :id HOPS :hops LIMIT 2 OFFSET 6", focus);
  EXPECT_FALSE(last.truncated);
  EXPECT_EQ(last.rows, Rows{expanded.back()});
  EXPECT_TRUE(engine.query("GRAPH CALLS AROUND :id", {{"id", isolated}}).rows.empty());

  const auto distance =
      sq::graph_distances(*engine.code_graph(), static_cast<std::uint32_t>(first), 2);
  EXPECT_EQ(distance.at(first - 1), 0U);
  EXPECT_EQ(distance.at(second - 1), 2U);
  EXPECT_EQ(distance.at(isolated - 1), sq::graph_unreachable);
}

TEST(NativeGraph, AroundReportsUnresolvedSitesAtTheCallersDistance) {
  sq::QueryEngine engine({sq::parse_file("chain.js", R"(function root() { middle(); }
function middle() { leaf(); }
function leaf() { missingCall(); }
)", "javascript")});
  const auto root = id_for(engine.query("GRAPH FUNCTIONS").rows, "root");
  ASSERT_GT(root, 0);
  const auto result = engine.query("GRAPH CALLS AROUND :root HOPS 2", {{"root", root}});
  ASSERT_EQ(result.rows.size(), 3U);
  const auto &site = result.rows.back();
  EXPECT_TRUE(std::holds_alternative<std::monostate>(site[1]));
  EXPECT_EQ(std::get<std::string>(site[2]), "missingCall");
  EXPECT_EQ(std::get<std::int64_t>(site[7]), 2);
}

TEST(NativeGraph, PagesAnUnfocusedViewAtTheDefaultAndMaximumSizes) {
  std::string source = "function entry() {\n";
  for (int index = 0; index < 1105; ++index) {
    source += "  invoke();\n";
  }
  source += "}\n";
  sq::QueryEngine engine({sq::parse_file("long.js", source, "javascript")});

  const auto first = engine.query("GRAPH CALLS");
  ASSERT_EQ(first.rows.size(), 100U);
  EXPECT_TRUE(first.truncated);
  EXPECT_EQ(first.graph_offset, 0U);
  for (const auto &row : first.rows) {
    EXPECT_EQ(std::get<std::int64_t>(row[7]), 1);
  }

  const auto max = engine.query("GRAPH CALLS LIMIT 1000");
  ASSERT_EQ(max.rows.size(), 1000U);
  EXPECT_TRUE(max.truncated);
  EXPECT_EQ(first.rows, Rows(max.rows.begin(), max.rows.begin() + 100));

  const auto last = engine.query("GRAPH CALLS LIMIT 105 OFFSET 1000");
  ASSERT_EQ(last.rows.size(), 105U);
  EXPECT_FALSE(last.truncated);
  EXPECT_EQ(last.graph_offset, 1000U);
  EXPECT_EQ(std::get<std::int64_t>(last.rows.front()[4]),
            std::get<std::int64_t>(max.rows.back()[4]) + 1);

  const auto empty = engine.query("GRAPH CALLS LIMIT 100 OFFSET 1105");
  EXPECT_TRUE(empty.rows.empty());
  EXPECT_FALSE(empty.truncated);
}

TEST(NativeGraph, RejectsMalformedStatementsAndBindingsAndRecovers) {
  auto engine = snapshot();
  for (const auto *input : {"GRAPH UNKNOWN", "GRAPH FILES FILE 'app''s.js'",
                            "GRAPH FUNCTIONS FILE 'unterminated", "GRAPH FUNCTIONS FILE ''",
                            "GRAPH FUNCTIONS FILE :missing",
                            "GRAPH CALLS HOPS 2", "GRAPH CALLS FROM 0", "GRAPH CALLS TO 4294967296",
                            "GRAPH CALLS FROM 999", "GRAPH CALLS TO 1 HOPS 0", "GRAPH CALLS AROUND",
                            "GRAPH CALLS AROUND 999",
                            "GRAPH OFFSET 1", "GRAPH LIMIT 0", "GRAPH LIMIT 1001",
                            "GRAPH LIMIT 2 OFFSET -1", "GRAPH LIMIT 999999999999999999999",
                            "GRAPH JSON LIMIT 2", "GRAPH; SELECT 1", "GRAPH;;"}) {
    EXPECT_THROW(engine.query(input), sq::QueryError) << input;
  }
  EXPECT_THROW(engine.query("GRAPH LIMIT :size", {{"size", std::string("2")}}), sq::QueryError);
  EXPECT_THROW(engine.query("GRAPH FUNCTIONS FILE :path", {{"path", std::int64_t{2}}}),
               sq::QueryError);
  EXPECT_THROW(engine.query("GRAPH FUNCTIONS FILE :path",
                            {{"path", std::string("app\0.js", 7)}}),
               sq::QueryError);
  EXPECT_EQ(engine.query("GRAPH").rows.size(), 2U);
  EXPECT_EQ(std::get<std::int64_t>(engine.query("SELECT 1").rows[0][0]), 1);
}

TEST(NativeGraph, ReadersShareTheLazySnapshotAcrossConcurrentQueries) {
  auto engine = snapshot();
  const auto run = [](std::unique_ptr<sq::QueryEngine> reader) {
    const auto result = reader->query("GRAPH CALLS");
    return std::make_pair(result.rows, reader->code_graph());
  };
  auto a = std::async(std::launch::async, run, engine.reader());
  auto b = std::async(std::launch::async, run, engine.reader());
  const auto first = a.get();
  const auto second = b.get();
  EXPECT_EQ(first.first.size(), 7U);
  EXPECT_EQ(first.first, second.first);
  EXPECT_EQ(first.second, second.second);
  EXPECT_EQ(first.second, engine.code_graph());
}

TEST(NativeGraph, LifecycleAndPrebuiltTargetsProduceTheSameGraph) {
  auto first = snapshot();
  auto second = snapshot();
  auto walker = second.reader();
  constexpr auto lifecycle = "LIFECYCLE FROM 'app''s.js' LINE 1 COLUMN 16 SYMBOL 'payload'";
  const auto calls = first.query("GRAPH CALLS").rows;
  ASSERT_EQ(calls.size(), 7U);
  const auto walk = walker->query(lifecycle).rows;
  ASSERT_FALSE(walk.empty());

  EXPECT_EQ(second.query("GRAPH CALLS").rows, calls);
  EXPECT_EQ(first.query(lifecycle).rows, walk);
  auto indexed = snapshot(sq::CallGraphIndex::enabled);
  EXPECT_EQ(indexed.query("GRAPH CALLS").rows, calls);
}
} // namespace
