#include "native/pack.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <thread>
#include <utility>

namespace {

TEST(QueryPackTest, KeepsSourceLinesAndQuotedSemicolons) {
  const auto queries =
      sq::parse_query_pack("\xef\xbb\xbf-- header;\r\n"
                           "/* first ; comment */\n"
                           "SELECT 'escaped ''; quote' AS [label; name], 1 AS `tick; name`;\n"
                           "; /* separator; */ SELECT\n"
                           "  'last; value' AS \"quoted; name\" -- end of file\n",
                           "fixture.sql");
  ASSERT_EQ(queries.size(), 2U);
  EXPECT_EQ(queries[0].source, "fixture.sql");
  EXPECT_EQ(queries[0].line, 3U);
  EXPECT_EQ(queries[0].sql, "SELECT 'escaped ''; quote' AS [label; name], 1 AS `tick; name`;");
  EXPECT_EQ(queries[1].line, 4U);
  EXPECT_NE(queries[1].sql.find("'last; value'"), std::string::npos);
  EXPECT_TRUE(sq::parse_query_pack("; -- empty;\n /* empty */", "empty.sql").empty());
}

TEST(QueryPackTest, RejectsShellCommandsMalformedTextAndExcessStatements) {
  EXPECT_THROW(sq::parse_query_pack("SELECT 1;\n.reload\nSELECT 2;", "dot.sql"),
               std::invalid_argument);
  EXPECT_THROW(sq::parse_query_pack("SELECT 'open", "quote.sql"), std::invalid_argument);
  EXPECT_THROW(sq::parse_query_pack("/* open", "comment.sql"), std::invalid_argument);
  EXPECT_THROW(sq::parse_query_pack("SELECT '\xff';", "encoding.sql"), std::invalid_argument);
  std::string oversized(std::size_t{1024} * 1024 + 1, ' ');
  EXPECT_THROW(sq::parse_query_pack(oversized, "size.sql"), std::invalid_argument);
  std::string too_many;
  for (std::size_t i = 0; i <= sq::max_pack_queries; ++i) {
    too_many += "SELECT 1;";
  }
  EXPECT_THROW(sq::parse_query_pack(too_many, "count.sql"), std::invalid_argument);
}

TEST(QueryPackTest, UsesExplicitIdsOrFallsBackToInputOrder) {
  const auto queries = sq::parse_query_pack(
      "-- id: inventory-v1\nSELECT 1;\n-- SQL comment\nSELECT 2;", "fixture.sql");
  ASSERT_EQ(queries.size(), 2U);
  EXPECT_EQ(sq::pack_query_id(queries[0], 0), "inventory-v1");
  EXPECT_EQ(sq::pack_query_id(queries[1], 1), "query-2");
  EXPECT_EQ(queries[0].line, 2U);
  EXPECT_THROW(sq::parse_query_pack("-- id: bad id\nSELECT 1;", "id.sql"), std::invalid_argument);
  EXPECT_THROW(sq::parse_query_pack("-- id: dangling\n", "id.sql"), std::invalid_argument);
  const auto duplicates =
      sq::parse_query_pack("-- id: repeated\nSELECT 1;\n-- id: repeated\nSELECT 2;", "ids.sql");
  sq::QueryEngine engine({});
  EXPECT_THROW(sq::run_query_pack(engine, {}, duplicates, 2, {}), std::invalid_argument);
}

TEST(QueryPackTest, RowExpectationCommentsApplyOnlyWithOptIn) {
  constexpr auto script = "-- id: none\r\n"
                          "-- expect-rows: 0\r\nSELECT 0 WHERE 0;\n"
                          "-- expect-rows-other: 0\n-- expect-rows_suffix: 0\nSELECT 1;\n"
                          "-- expect-rows: 9223372036854775807\nSELECT 2";
  const auto checked = sq::parse_query_pack(script, "counts.sql", true);
  ASSERT_EQ(checked.size(), 3U);
  EXPECT_EQ(checked[0].id, "none");
  EXPECT_EQ(checked[0].line, 3U);
  EXPECT_EQ(checked[0].expected_rows, 0);
  EXPECT_FALSE(checked[1].expected_rows.has_value());
  EXPECT_EQ(checked[2].expected_rows, std::numeric_limits<std::int64_t>::max());
  EXPECT_NO_THROW(sq::require_pack_expectations(checked));

  const auto unchecked = sq::parse_query_pack(script, "counts.sql");
  ASSERT_EQ(unchecked.size(), 3U);
  EXPECT_FALSE(unchecked[0].expected_rows.has_value());
  EXPECT_THROW(sq::require_pack_expectations(unchecked), std::invalid_argument);
}

TEST(QueryPackTest, RejectsMalformedDuplicateAndDanglingRowExpectations) {
  for (const auto *script : {
           "-- expect-rows: -1\nSELECT 1;",
           "-- expect-rows: +1\nSELECT 1;",
           "-- expect-rows: 1.0\nSELECT 1;",
           "-- expect-rows: 9223372036854775808\nSELECT 1;",
           "-- expect-rows:\nSELECT 1;",
           "-- expect-rows\nSELECT 1;",
           "-- expect-rows 0\nSELECT 1;",
           "-- expect-rows : 0\nSELECT 1;",
           "-- expect-rows=0\nSELECT 1;",
           "-- expect-rows: 0\n-- expect-rows: 1\nSELECT 1;",
           "SELECT 1;\n-- expect-rows: 1\n",
       }) {
    SCOPED_TRACE(script);
    EXPECT_THROW(sq::parse_query_pack(script, "counts.sql", true), std::invalid_argument);
    EXPECT_NO_THROW(sq::parse_query_pack(script, "counts.sql"));
  }
}

TEST(QueryPackTest, DeliversParallelResultsOnTheCallerThreadInInputOrder) {
  sq::SourceFile file{"card.js", "javascript", {}, false, {}, {}};
  sq::QueryEngine engine({file});
  const auto queries = sq::parse_query_pack("SELECT path FROM files WHERE path = :wanted;\n"
                                            "SELECT missing FROM files;\n"
                                            "SELECT path FROM files WHERE 0;\n"
                                            "SELECT 'recovered';\n",
                                            "parallel.sql");
  const sq::Bindings bindings{{"wanted", std::string("card.js")}};
  const auto caller = std::this_thread::get_id();
  std::vector<sq::PackOutcome> results;
  sq::run_query_pack(engine, bindings, queries, 3,
                     [&](std::size_t index, const sq::PackQuery &query, sq::PackOutcome outcome) {
                       EXPECT_EQ(std::this_thread::get_id(), caller);
                       EXPECT_EQ(index, results.size());
                       EXPECT_EQ(query.line, index + 1);
                       results.push_back(std::move(outcome));
                     });
  ASSERT_EQ(results.size(), 4U);
  EXPECT_EQ(std::get<sq::Result>(results[0]).rows,
            (std::vector<std::vector<sq::Value>>{{std::string("card.js")}}));
  EXPECT_NE(std::get<std::string>(results[1]).find("missing"), std::string::npos);
  EXPECT_TRUE(std::get<sq::Result>(results[2]).rows.empty());
  EXPECT_EQ(std::get<sq::Result>(results[3]).rows,
            (std::vector<std::vector<sq::Value>>{{std::string("recovered")}}));
  EXPECT_THROW(sq::run_query_pack(engine, bindings, queries, 9, {}), std::invalid_argument);
}
} // namespace
