#include "parser.hpp"
#include "sql.hpp"

#include <future>
#include <gtest/gtest.h>

namespace {
sq::QueryEngine snapshot() {
  return sq::QueryEngine({
      sq::parse_file("app.js", R"(import { caption } from './layout.js';
import { show } from './board.js';

export function publish(title, compact) {
  let label = caption(title);
  if (compact) {
    label = '…';
  } else {
    show(label);
  }
  show(label);
}
)", "javascript"),
      sq::parse_file("layout.js", R"(export function caption(text) {
  const line = text;
  return line;
}
)", "javascript"),
      sq::parse_file("board.js", "export function show(item) { return item; }", "javascript")});
}

constexpr auto path_query = "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 SYMBOL 'title' "
                            "TO 'board.js' LINE 1 COLUMN 22 SYMBOL 'item'";

TEST(LifecycleQuery, TracksTheSameCallThroughReturnBranchAndJoin) {
  auto engine = snapshot();
  const auto result = engine.query(path_query);
  EXPECT_FALSE(result.truncated);
  ASSERT_FALSE(result.rows.empty());
  EXPECT_TRUE(std::holds_alternative<std::monostate>(result.rows.front().at(1)));
  bool returned = false, joined = false, sibling = false;
  int destinations = 0;
  for (const auto &row : result.rows) {
    EXPECT_EQ(row.size(), result.columns.size());
    EXPECT_EQ(std::get<std::string>(row[13]), "reached");
    returned |= std::get<std::string>(row[4]) == "return";
    joined |= std::get<std::string>(row[4]) == "join";
    sibling |= std::get<std::string>(row[11]).find("else") != std::string::npos;
    destinations += std::get<std::string>(row[12]) == "destination";
  }
  EXPECT_TRUE(returned);
  EXPECT_TRUE(joined);
  EXPECT_TRUE(sibling);
  EXPECT_EQ(destinations, 2);
}

TEST(LifecycleQuery, SeparatesOverwritesFromUnfinishedSearches) {
  auto engine = snapshot();
  auto result = engine.query("/* test */ lifecycle FROM :path LINE 4 COLUMN 25 "
                             "TO 'app.js' LINE 7 COLUMN 5;", {{"path", std::string("app.js")}});
  EXPECT_FALSE(result.truncated);
  EXPECT_EQ(std::get<std::string>(result.rows.at(0).at(13)), "not observed");
  result = engine.query(std::string(path_query) + " DEPTH 2;");
  EXPECT_TRUE(result.truncated);
  EXPECT_EQ(std::get<std::string>(result.rows.at(0).at(13)), "limited");
  auto open = engine.query("LIFECYCLE FROM 'app.js' LINE 5 COLUMN 23");
  EXPECT_EQ(std::get<std::string>(open.rows.at(0).at(4)), "argument");
  EXPECT_EQ(std::get<std::string>(open.rows.at(0).at(13)), "open");
}

TEST(LifecycleQuery, RejectsMalformedOrMissingAnchorsAndRecovers) {
  auto engine = snapshot();
  for (const auto *input : {"LIFECYCLE", "LIFECYCLE FROM 'app.js' LINE 0 COLUMN 1",
                            "LIFECYCLE FROM :missing LINE 4 COLUMN 25",
                            "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 SYMBOL 'other'",
                            "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 DEPTH 65",
                            "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25; SELECT 1",
                            "LIFECYCLE FROM 'missing.js' LINE 1 COLUMN 1"}) {
    EXPECT_THROW(engine.query(input), sq::QueryError);
  }
  EXPECT_FALSE(engine.query(path_query).rows.empty());
}

TEST(LifecycleQuery, IndependentReadersCanStartTheFirstWalkTogether) {
  const auto run = [](std::unique_ptr<sq::QueryEngine> reader) {
    return reader->query(path_query).rows;
  };
  auto engine = snapshot();
  auto one = std::async(std::launch::async, run, engine.reader());
  auto two = std::async(std::launch::async, run, engine.reader());
  const auto first = one.get();
  EXPECT_FALSE(first.empty());
  EXPECT_EQ(first, two.get());
}
} // namespace
