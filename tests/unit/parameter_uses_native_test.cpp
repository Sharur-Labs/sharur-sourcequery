#include "flow.hpp"
#include "parser.hpp"
#include "sql.hpp"

#include <array>
#include <gtest/gtest.h>
#include <limits>

namespace {
using Number = std::int64_t;
using sq::Value;
using Rows = std::vector<std::vector<Value>>;

TEST(ParameterUses, RoundTripsVarintBoundariesAndSignedCoordinates) {
  constexpr auto max_index = std::numeric_limits<std::uint32_t>::max();
  constexpr auto min_coordinate = std::numeric_limits<int>::min();
  constexpr auto max_coordinate = std::numeric_limits<int>::max();
  constexpr std::array<sq::ParameterUse, 6> expected{{
      {0, 0, 0, 0, 0},
      {127, 127, 128, 128, 127},
      {128, 128, 127, 16383, 16384},
      {16384, 16383, 16384, 0x1fffff, 0x200000},
      {0x10000000, max_coordinate, min_coordinate, 0xfffffff, max_index},
      {max_index, -1, -128, max_index, 0x10000000},
  }};
  sq::ParameterUses uses;
  EXPECT_EQ(uses.size(), 0U);
  uses.for_each([](sq::ParameterUse) { ADD_FAILURE() << "Empty use sequence emitted a record"; });
  for (const auto &use : expected) {
    uses.push_back(use);
  }
  uses.shrink_to_fit();
  const auto copied = uses;
  uses = {};
  EXPECT_EQ(uses.size(), 0U);
  ASSERT_EQ(copied.size(), expected.size());
  std::size_t index = 0;
  copied.for_each([&](const sq::ParameterUse &use) {
    const auto &original = expected.at(index++);
    EXPECT_EQ(use.parameter, original.parameter);
    EXPECT_EQ(use.line, original.line);
    EXPECT_EQ(use.column, original.column);
    EXPECT_EQ(use.argument, original.argument);
    EXPECT_EQ(use.alias, original.alias);
  });
  EXPECT_EQ(index, expected.size());
}

TEST(ParameterUses, AppendingReferencesKeepsEarlierAliasPaths) {
  sq::Function function;
  function.name = "publish";
  function.parameters.push_back({"title", 1, 1, 1});
  function.assignments.push_back({"first", {"title"}, 10});
  function.assignments.push_back({"second", {"first"}, 20});
  sq::resolve_parameter_uses(function, {{"first", 15, 2, 1}}, {});
  sq::resolve_parameter_uses(function, {{"second", 25, 3, 1}, {"title", 26, 3, 9}}, {});
  sq::QueryEngine engine({{"card.js", "javascript", {function}, false, {}, {}}});
  const auto result = engine.query("LOCATE 'title'");
  ASSERT_EQ(result.rows.size(), 3U);
  EXPECT_EQ(result.rows[0].back(), Value{"first"});
  EXPECT_EQ(result.rows[1].back(), Value{"first -> second"});
  EXPECT_EQ(result.rows[2].back(), Value{""});
}

TEST(ParameterUses, SharesAliasPrefixesAcrossUsesAndPreservesOrderAfterCopy) {
  std::string source = "function publish(title) {\n";
  std::string previous = "title";
  std::string path;
  for (int i = 0; i < 200; ++i) {
    const auto name = "label" + std::to_string(i);
    source += "const " + name + " = " + previous + ";\n";
    if (i != 0) {
      path += " -> ";
    }
    path += name;
    previous = name;
  }
  source += "render(label199, label2, label199);\n}";
  auto file = sq::parse_file("card.js", source, "javascript");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  EXPECT_EQ(file.functions.front().parameter_use_aliases.size(), 200U);
  sq::QueryEngine engine({file});
  file = {};
  const auto result = engine.query("LOCATE 'title'");
  ASSERT_EQ(result.rows.size(), 203U);
  EXPECT_EQ(result.rows[200].back(), Value{path});
  EXPECT_EQ(result.rows[201].back(), Value{"label0 -> label1 -> label2"});
  EXPECT_EQ(result.rows[202].back(), Value{path});
}

TEST(ParameterUses, LocatesJavascriptReadsInsideDestructuringAssignments) {
  auto file = sq::parse_file("entry.js", R"js(function show(name, items) {
  let alias = name;
  ({[name]: alias, other: [name.member = fallback(name), state[name], name]} = items);
  render(alias, name);
})js",
                             "javascript");
  ASSERT_FALSE(file.has_errors);
  sq::QueryEngine engine({std::move(file)});
  const Value null = std::monostate{};
  const Rows expected{
      {"entry.js", Number{2}, Number{15}, "show", "name", null, null, ""},
      {"entry.js", Number{3}, Number{6}, "show", "name", null, null, ""},
      {"entry.js", Number{3}, Number{28}, "show", "name", null, null, ""},
      {"entry.js", Number{3}, Number{51}, "show", "name", "fallback", Number{1}, ""},
      {"entry.js", Number{3}, Number{64}, "show", "name", null, null, ""},
      {"entry.js", Number{4}, Number{17}, "show", "name", "render", Number{2}, ""},
  };
  EXPECT_EQ(engine.query("LOCATE 'name'").rows, expected);
}

TEST(ParameterUses, LocatesPythonReadsInsideUnpackingAssignments) {
  auto file = sq::parse_file("entry.py", R"py(def show(name, items):
    alias = name
    (alias.field, name[name], *alias), name = items
    render(alias, name)
)py",
                             "python");
  ASSERT_FALSE(file.has_errors);
  sq::QueryEngine engine({std::move(file)});
  const Value null = std::monostate{};
  const Rows expected{
      {"entry.py", Number{2}, Number{13}, "show", "name", null, null, ""},
      {"entry.py", Number{3}, Number{6}, "show", "name", null, null, "alias"},
      {"entry.py", Number{3}, Number{19}, "show", "name", null, null, ""},
      {"entry.py", Number{3}, Number{24}, "show", "name", null, null, ""},
      {"entry.py", Number{4}, Number{19}, "show", "name", "render", Number{2}, ""},
  };
  EXPECT_EQ(engine.query("LOCATE 'name'").rows, expected);
}

TEST(ParameterUses, LocatesCppMethodReceiversInNestedCallExpressions) {
  auto file = sq::parse_file("value.hpp", R"cpp(static Value build(const string &data) {
    return make(convert(data.c_str()), data.size());
})cpp", "cpp");
  ASSERT_FALSE(file.has_errors);
  sq::QueryEngine engine({std::move(file)});
  const auto result = engine.query("LOCATE 'data'");
  ASSERT_EQ(result.rows.size(), 2U);
  EXPECT_EQ(result.rows[0][2], Value{Number{25}});
  EXPECT_EQ(result.rows[1][2], Value{Number{40}});
  for (const auto &row : result.rows) {
    EXPECT_EQ(row[3], Value{"build"});
    EXPECT_EQ(row[6], Value{std::monostate{}});
  }
  EXPECT_EQ(engine.query("CALLS FROM 'build'").rows.size(), 4U);
}

TEST(ParameterUses, LocatesExactCSharpAndJavaArguments) {
  constexpr auto source = R"code(class Page {
  int show(int item) {
    int copy = item;
    Ignore(obj.item);
    return Send(item + Inner(item), copy);
  }
})code";
  const Value null = std::monostate{};
  const Rows expected{
      {"entry", Number{3}, Number{16}, "show", "item", null, null, ""},
      {"entry", Number{5}, Number{17}, "show", "item", "Send", Number{1}, ""},
      {"entry", Number{5}, Number{30}, "show", "item", "Inner", Number{1}, ""},
      {"entry", Number{5}, Number{37}, "show", "item", "Send", Number{2}, "copy"},
  };
  for (const auto *language : {"csharp", "java"}) {
    SCOPED_TRACE(language);
    auto file = sq::parse_file("entry", source, language);
    ASSERT_FALSE(file.has_errors);
    sq::QueryEngine engine({std::move(file)});
    EXPECT_EQ(engine.query("LOCATE 'item'").rows, expected);
  }
}

TEST(ParameterUses, LocatesEscapedCSharpReferencesWithoutMatchingKeywordLabels) {
  auto file = sq::parse_file("entry.cs", R"cs(class Page {
  int show(int @label) {
    return Call(label: @label, @label);
  }
})cs",
                             "csharp");
  ASSERT_FALSE(file.has_errors);
  sq::QueryEngine engine({std::move(file)});
  const Rows expected{
      {"entry.cs", Number{3}, Number{24}, "show", "label", "Call", Number{1}, ""},
      {"entry.cs", Number{3}, Number{32}, "show", "label", "Call", Number{2}, ""},
  };
  EXPECT_EQ(engine.query("LOCATE 'label'").rows, expected);
}

TEST(ParameterUses, LocatesRubyCommandCallsAndShorthandKeywords) {
  auto file = sq::parse_file("entry.rb", R"ruby(class Page
  def show(item:)
    copy = item
    outer item + inner(item), copy
    proxy.outer(item: item)
    proxy.outer(item:)
    wrapper do |item|
      outer item
    end
    return copy
  end
end
)ruby",
                             "ruby");
  ASSERT_FALSE(file.has_errors);
  sq::QueryEngine engine({std::move(file)});
  const Value null = std::monostate{};
  const Rows expected{
      {"entry.rb", Number{3}, Number{12}, "show", "item", null, null, ""},
      {"entry.rb", Number{4}, Number{11}, "show", "item", "outer", Number{1}, ""},
      {"entry.rb", Number{4}, Number{24}, "show", "item", "inner", Number{1}, ""},
      {"entry.rb", Number{4}, Number{31}, "show", "item", "outer", Number{2}, "copy"},
      {"entry.rb", Number{5}, Number{23}, "show", "item", "proxy.outer", Number{1}, ""},
      {"entry.rb", Number{6}, Number{17}, "show", "item", "proxy.outer", Number{1}, ""},
      {"entry.rb", Number{10}, Number{12}, "show", "item", null, null, "copy"},
  };
  EXPECT_EQ(engine.query("LOCATE 'item'").rows, expected);
  EXPECT_TRUE(engine.query("LOCATE 'copy'").rows.empty());
}
} // namespace
