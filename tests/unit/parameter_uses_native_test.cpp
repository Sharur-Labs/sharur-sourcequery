#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

namespace {
using Number = std::int64_t;
using sq::Value;
using Rows = std::vector<std::vector<Value>>;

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
