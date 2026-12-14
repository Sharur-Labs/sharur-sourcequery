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
TEST(LifecycleQuery, CycleIntoOriginKeepsAnExplicitSourceRow) {
  sq::QueryEngine engine({sq::parse_file("again.js", "function again(x) { return again(x); }",
                                         "javascript")});
  const auto result = engine.query("LIFECYCLE FROM 'again.js' LINE 1 COLUMN 21");
  ASSERT_GE(result.rows.size(), 3U);
  const auto &source = result.rows.front();
  EXPECT_EQ(std::get<std::int64_t>(source[0]), 0);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(source[1]));
  EXPECT_EQ(std::get<std::string>(source[2]), "source");
  bool cycle = false;
  for (const auto &row : result.rows) {
    cycle |= std::get<std::int64_t>(row[0]) == 0 && std::get<std::string>(row[2]) == "cycle";
  }
  EXPECT_TRUE(cycle);
}

TEST(LifecycleQuery, KeepsThePathWhenTheDestinationWouldFallPastTheOutputCap) {
  std::string text = "function feed(x) {\n";
  for (int i = 0; i < 1001; ++i) {
    text += "  log(x);\n";
  }
  text += "  done(x); }";
  sq::QueryEngine engine({sq::parse_file("stack.js", text, "javascript")});
  const auto result = engine.query(
      "LIFECYCLE FROM 'stack.js' LINE 1 COLUMN 15 TO 'stack.js' LINE 1003 COLUMN 8");
  ASSERT_EQ(result.rows.size(), 1000U);
  EXPECT_TRUE(result.truncated);
  EXPECT_EQ(std::get<std::string>(result.rows[0][2]), "source");
  EXPECT_EQ(std::get<std::int64_t>(result.rows[1][1]), 0);
  EXPECT_EQ(std::get<std::int64_t>(result.rows[1][7]), 1003);
  EXPECT_EQ(std::get<std::string>(result.rows[1][12]), "destination");
}
TEST(LifecycleQuery, ReturnCanReachAnAliasedCallWithNoArguments) {
  sq::QueryEngine engine({
      sq::parse_file("titles.js", "export function title() { const text = 'Guest'; return text; }",
                     "javascript"),
      sq::parse_file("board.js", R"(import { title as caption } from './titles.js';
function page() {
  const heading = caption();
  show(heading);
}
function other() {
  return;
  const heading = caption();
  show(heading);
})", "javascript")});
  const auto result = engine.query("LIFECYCLE FROM 'titles.js' LINE 1 COLUMN 33 SYMBOL 'text' "
                                   "TO 'board.js' LINE 4 COLUMN 8 SYMBOL 'heading'");
  ASSERT_FALSE(result.rows.empty());
  EXPECT_EQ(std::get<std::string>(result.rows[0][13]), "reached");
  for (const auto &row : result.rows) {
    EXPECT_NE(std::get<std::string>(row[9]), "other");
  }
  const auto args = engine.query("SELECT count(*) FROM argument_links");
  EXPECT_EQ(std::get<std::int64_t>(args.rows.at(0)[0]), 2);
}
} // namespace
