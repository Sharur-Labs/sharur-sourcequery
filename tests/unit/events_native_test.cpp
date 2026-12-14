#include "native/parser.hpp"
#include "native/sql.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>

namespace {
constexpr std::string_view source = "export function badge(title) {\n"
                                    "  const café = title; const card = café;\n"
                                    "  show(card);\n"
                                    "  return card;\n"
                                    "}\n"
                                    "function show(text) { return text; }\n";

TEST(NativeEvents, ListsAssignmentsAtTheirUtf8ByteColumnsAndGeneratesUsableAnchors) {
  sq::QueryEngine engine({sq::parse_file("badge's.js", source, "javascript")});
  auto reader = engine.reader();
  const sq::Bindings parameters{{"path", std::string("badge's.js")}};
  const auto result = reader->query("/* picker */ EvEnTs :path LINE 2;", parameters);
  EXPECT_EQ(result.columns, (sq::Names{"path", "line", "column", "function_name", "kind", "symbol",
                                       "position", "anchor_status", "lifecycle_from"}));
  ASSERT_EQ(result.rows.size(), 2U);
  EXPECT_EQ(result.rows[0][2], sq::Value(9));
  EXPECT_EQ(result.rows[0][5], sq::Value(std::string("café")));
  EXPECT_EQ(result.rows[1][2], sq::Value(30));
  EXPECT_EQ(result.rows[1][3], sq::Value(std::string("badge")));
  EXPECT_EQ(result.rows[1][4], sq::Value(std::string("assignment")));
  EXPECT_EQ(result.rows[1][5], sq::Value(std::string("card")));
  EXPECT_EQ(result.rows[1][7], sq::Value(std::string("ready")));
  const auto &command = std::get<std::string>(result.rows[1][8]);
  EXPECT_EQ(command, "LIFECYCLE FROM 'badge''s.js' LINE 2 COLUMN 30;");
  const auto walk = reader->query(command);
  ASSERT_FALSE(walk.rows.empty());
  EXPECT_EQ(walk.rows[0][4], sq::Value(std::string("assignment")));
  EXPECT_EQ(walk.rows[0][5], sq::Value(std::string("card")));
}

TEST(NativeEvents, ListsAllOtherSourceAnchorKindsAndReturnsEmptyForMissingLocations) {
  sq::QueryEngine engine({sq::parse_file("badges.js", source, "javascript")});
  const auto definition = engine.query("EVENTS 'badges.js' LINE 1");
  ASSERT_EQ(definition.rows.size(), 1U);
  EXPECT_EQ(definition.rows.front()[4], sq::Value(std::string("parameter")));
  EXPECT_EQ(definition.rows.front()[5], sq::Value(std::string("title")));
  EXPECT_EQ(definition.rows.front()[6], sq::Value(1));
  const auto call = engine.query("EVENTS 'badges.js' LINE 3");
  ASSERT_EQ(call.rows.size(), 2U);
  EXPECT_EQ(call.rows[0][4], sq::Value(std::string("call_result")));
  EXPECT_EQ(call.rows[0][5], sq::Value(std::string("show")));
  EXPECT_EQ(call.rows[1][4], sq::Value(std::string("argument")));
  EXPECT_EQ(call.rows[1][5], sq::Value(std::string("card")));
  EXPECT_EQ(call.rows[1][6], sq::Value(1));
  const auto returned = engine.query("EVENTS 'badges.js' LINE 4");
  ASSERT_EQ(returned.rows.size(), 1U);
  EXPECT_EQ(returned.rows.front()[4], sq::Value(std::string("return")));
  EXPECT_EQ(returned.rows.front()[5], sq::Value(std::string("card")));
  EXPECT_TRUE(engine.query("EVENTS 'badges.js' LINE 5").rows.empty());
  EXPECT_TRUE(engine.query("EVENTS 'absent.js' LINE 2").rows.empty());
}

TEST(NativeEvents, AddsSymbolOnlyWhenItSelectsOneEvent) {
  sq::Function definition{};
  definition.name = "duplicate_coordinates";
  definition.line = definition.column = definition.end_line = 1;
  definition.parameters = {{"alpha", 1, 1, 16}, {"beta", 2, 1, 16}, {"alpha", 3, 1, 16}};
  sq::SourceFile file{"same.js", "javascript", {std::move(definition)}, false, {}, {}};
  sq::QueryEngine engine({std::move(file)});
  const auto events = engine.query("EVENTS 'same.js' LINE 1");
  ASSERT_EQ(events.rows.size(), 3U);
  for (const auto index : {0U, 2U}) {
    EXPECT_EQ(events.rows[index][7], sq::Value(std::string("ambiguous")));
    EXPECT_TRUE(std::holds_alternative<std::monostate>(events.rows[index][8]));
  }
  EXPECT_EQ(events.rows[1][7], sq::Value(std::string("ready")));
  const auto &command = std::get<std::string>(events.rows[1][8]);
  EXPECT_EQ(command, "LIFECYCLE FROM 'same.js' LINE 1 COLUMN 16 SYMBOL 'beta';");
  const auto walk = engine.query(command);
  ASSERT_FALSE(walk.rows.empty());
  EXPECT_EQ(walk.rows.front()[5], sq::Value(std::string("beta")));
}

TEST(NativeEvents, PreservesMultilineSymbolsWithoutOfferingUncopyableCommands) {
  sq::QueryEngine engine({sq::parse_file("nested.js",
                                         "function page(name) { render(label(\n"
                                         "    name\n"
                                         "  )); }\n"
                                         "function label(x){return x;}\n",
                                         "javascript")});
  const auto events = engine.query("EVENTS 'nested.js' LINE 1");
  ASSERT_EQ(events.rows.size(), 4U);
  const auto &argument = events.rows[2];
  const auto &call = events.rows[3];
  EXPECT_EQ(argument[2], sq::Value(30));
  EXPECT_EQ(argument[4], sq::Value(std::string("argument")));
  EXPECT_EQ(argument[5], sq::Value(std::string("label(\n    name\n  )")));
  EXPECT_EQ(argument[7], sq::Value(std::string("unavailable")));
  EXPECT_TRUE(std::holds_alternative<std::monostate>(argument[8]));

  EXPECT_EQ(call[2], argument[2]);
  EXPECT_EQ(call[4], sq::Value(std::string("call_result")));
  EXPECT_EQ(call[7], sq::Value(std::string("ready")));
  const auto &command = std::get<std::string>(call[8]);
  EXPECT_EQ(command, "LIFECYCLE FROM 'nested.js' LINE 1 COLUMN 30 SYMBOL 'label';");
  const auto call_walk = engine.query(command);
  ASSERT_FALSE(call_walk.rows.empty());
  EXPECT_EQ(call_walk.rows.front()[4], call[4]);

  const auto argument_walk = engine.query(
      "LIFECYCLE FROM 'nested.js' LINE 1 COLUMN 30 SYMBOL :symbol;", {{"symbol", argument[5]}});
  ASSERT_FALSE(argument_walk.rows.empty());
  EXPECT_EQ(argument_walk.rows.front()[4], argument[4]);
}

TEST(NativeEvents, TabInPathKeepsTypedAnchorButOmitsTheCommand) {
  const std::string path = "tab\tpath.js";
  sq::QueryEngine engine({sq::parse_file(path, "function label(x){return x;}\n", "javascript")});
  const sq::Bindings bindings{{"path", path}};
  const auto result = engine.query("EVENTS :path LINE 1", bindings);
  ASSERT_EQ(result.rows.size(), 2U);
  for (const auto &row : result.rows) {
    EXPECT_EQ(row[0], sq::Value(path));
    EXPECT_EQ(row[7], sq::Value(std::string("unavailable")));
    EXPECT_TRUE(std::holds_alternative<std::monostate>(row[8]));
  }
  const auto walk = engine.query("LIFECYCLE FROM :path LINE 1 COLUMN 16;", bindings);
  ASSERT_FALSE(walk.rows.empty());
  EXPECT_EQ(walk.rows.front()[6], sq::Value(path));
  EXPECT_EQ(walk.rows.front()[4], sq::Value(std::string("parameter")));
}

TEST(NativeEvents, SkipsInactiveAnchorsAfterAModeledReturn) {
  sq::QueryEngine engine({sq::parse_file("badge.js",
                                         "function badge(title) {\n"
                                         "  return title;\n"
                                         "  show(title);\n"
                                         "}\n",
                                         "javascript")});
  const auto retained = engine.query("EVENTS 'badge.js' LINE 2");
  ASSERT_EQ(retained.rows.size(), 1U);
  EXPECT_EQ(retained.rows.front()[7], sq::Value(std::string("ready")));
  EXPECT_TRUE(engine.query("EVENTS 'badge.js' LINE 3").rows.empty());
}

TEST(NativeEvents, RejectsInvalidQueriesAndLimitsWideEventLines) {
  sq::Function definition{};
  definition.name = "wide";
  definition.line = definition.column = definition.end_line = 1;
  for (int i = 1; i <= 1001; ++i) {
    definition.parameters.push_back({"item" + std::to_string(i), i, 1, i});
  }
  sq::SourceFile file{"wide.js", "javascript", {std::move(definition)}, false, {}, {}};
  sq::QueryEngine engine({std::move(file)});
  EXPECT_THROW(engine.query("EVENTS 'wide.js' LINE 0"), sq::QueryError);
  EXPECT_THROW(engine.query("EVENTS 'wide.js' LINE 1 LIMIT 2"), sq::QueryError);
  EXPECT_THROW(engine.query("EVENTS :path LINE 1"), sq::QueryError);
  EXPECT_THROW(engine.query("EVENTS :path LINE 1", {{"path", std::int64_t{1}}}), sq::QueryError);
  const auto events = engine.query("EVENTS 'wide.js' LINE 1");
  EXPECT_EQ(events.rows.size(), 1000U);
  EXPECT_TRUE(events.truncated);
}

} // namespace
