#include "native/context.hpp"
#include "native/sql.hpp"

#include <gtest/gtest.h>

namespace {
using sq::QueryEngine;
using sq::QueryError;
using sq::SourceContext;
using sq::SourceFile;
using Row = std::vector<sq::Value>;
using Number = std::int64_t;

SourceFile file(std::string path) { return {std::move(path), "python", {}, false, {}, {}}; }

TEST(SourceContext, BoundsNumberedLinesAndPreservesCrLfAndUtf8) {
  auto capture = std::make_shared<SourceContext>();
  capture->capture("gallery's.py", "# Café catalog\r\n\tlabel = 'Aurora'\r\n\r\n");
  QueryEngine index({file("gallery's.py")}, std::move(capture));
  auto reader = index.reader();
  const auto context = reader->query("/* view */ CoNtExT :path LINE 2 RADIUS 1; -- done",
                                     {{"path", std::string("gallery's.py")}});
  EXPECT_TRUE(context.source_context);
  EXPECT_EQ(context.columns, (sq::Names{"line", "source", "selected", "clipped"}));
  EXPECT_EQ(context.rows, (std::vector<Row>{{Number{1}, "# Café catalog", Number{0}, Number{0}},
                                            {Number{2}, "\tlabel = 'Aurora'", Number{1}, Number{0}},
                                            {Number{3}, "", Number{0}, Number{0}}}));
  EXPECT_EQ(index.query("CONTEXT 'gallery''s.py' LINE 4 RADIUS 3").rows.size(), 4U);
  EXPECT_THROW(index.query("CONTEXT 'gallery''s.py' LINE 5"), QueryError);
}

TEST(SourceContext, RequiresExplicitCaptureAndExactIndexedMembership) {
  QueryEngine without_capture({file("card.py")});
  EXPECT_THROW(without_capture.query("CONTEXT 'card.py' LINE 1"), QueryError);

  auto capture = std::make_shared<SourceContext>();
  capture->capture("card.py", "def card(): pass\n");
  capture->capture("unindexed.py", "fixture text\n");
  QueryEngine index({file("card.py")}, std::move(capture));
  for (const auto *query :
       {"CONTEXT 'unindexed.py' LINE 1", "CONTEXT './card.py' LINE 1",
        "CONTEXT '../card.py' LINE 1", "CONTEXT '/card.py' LINE 1", "CONTEXT 'card.py' LINE 0",
        "CONTEXT 'card.py' LINE 1 RADIUS 21", "CONTEXT 'card.py' LINE 1; SELECT 1;"}) {
    EXPECT_THROW(index.query(query), QueryError) << query;
  }
  EXPECT_THROW(index.query("CONTEXT :path LINE 1", {{"path", std::string("card.py\0bad", 11)}}),
               QueryError);
  EXPECT_EQ(index.query("CONTEXT 'card.py' LINE 1 RADIUS 0").rows.size(), 1U);
}

TEST(SourceContext, EnforcesCaptureBudgetsAndClipsOnUtf8Boundaries) {
  auto capture = std::make_shared<SourceContext>();
  constexpr std::size_t file_budget = std::size_t{512} * 1024;
  const std::string complete(file_budget, 'x');
  auto long_line = std::string(511, 'a') + "é tail";
  capture->capture("line.py", long_line);
  capture->capture("large.py", complete + 'x');
  for (int file = 0; file < 16; ++file) {
    capture->capture("part" + std::to_string(file) + ".py", complete);
  }
  capture->capture("overflow.py", std::string(file_budget, 'z'));
  QueryEngine index({file("line.py"), file("large.py"), file("overflow.py")}, std::move(capture));
  const auto context = index.query("CONTEXT 'line.py' LINE 1 RADIUS 0");
  ASSERT_EQ(context.rows.size(), 1U);
  EXPECT_EQ(context.rows.front(), (Row{Number{1}, std::string(511, 'a'), Number{1}, Number{1}}));
  EXPECT_THROW(index.query("CONTEXT 'large.py' LINE 1"), QueryError);
  EXPECT_THROW(index.query("CONTEXT 'overflow.py' LINE 1"), QueryError);
}
} // namespace
