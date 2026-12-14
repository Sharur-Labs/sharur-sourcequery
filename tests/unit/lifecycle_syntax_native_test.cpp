#include "native/parser.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string_view>

namespace {

struct Fixture {
  std::string_view language;
  std::string_view source;
};

constexpr std::array<Fixture, 8> fixtures{{
    {"python", R"(
def forward(title, enabled):
    alias = label(title)
    if enabled:
        alias = 'fallback'
        return alias
    else:
        display(alias)
    return alias
)"},
    {"javascript", R"(
function forward(title, enabled) {
  let alias = label(title);
  if (enabled) {
    alias = 'fallback';
    return alias;
  } else {
    display(alias);
  }
  return alias;
}
)"},
    {"typescript", R"(
function forward(title: string, enabled: boolean): string {
  let alias = label(title);
  if (enabled) {
    alias = 'fallback';
    return alias;
  } else {
    display(alias);
  }
  return alias;
}
)"},
    {"tsx", R"(
function forward(title: string, enabled: boolean): string {
  let alias = label(title);
  if (enabled) {
    alias = 'fallback';
    return alias;
  } else {
    display(<Caption>{alias}</Caption>);
  }
  return alias;
}
)"},
    {"c", R"(
const char* forward(const char* title, int enabled) {
  const char* alias = label(title);
  if (enabled) {
    alias = "fallback";
    return alias;
  } else {
    display(alias);
  }
  return alias;
}
)"},
    {"cpp", R"(
std::string forward(std::string title, bool enabled) {
  auto alias = label(title);
  if (enabled) {
    alias = "fallback";
    return alias;
  } else {
    display(alias);
  }
  return alias;
}
)"},
    {"rust", R"(
fn forward<'a>(title: &'a str, enabled: bool) -> &'a str {
    let mut alias = label(title);
    if enabled {
        alias = "fallback";
        return alias;
    } else {
        display(alias);
    }
    alias
}
)"},
    {"go", R"(
package captions
func forward(title string, enabled bool) string {
    alias := label(title)
    if enabled {
        alias = "fallback"
        return alias
    } else {
        display(alias)
    }
    return alias
}
)"},
}};

TEST(LifecycleSyntax, RecordsDirectResultBranchWriteSiblingCallAndExitForEveryGrammar) {
  for (const auto &fixture : fixtures) {
    SCOPED_TRACE(fixture.language);
    const auto file = sq::parse_file("captions", fixture.source, std::string(fixture.language));
    ASSERT_FALSE(file.has_errors);
    ASSERT_EQ(file.functions.size(), 1U);
    const auto &function = file.functions.front();
    ASSERT_EQ(function.assignments.size(), 2U);
    ASSERT_EQ(function.calls.size(), 2U);
    ASSERT_EQ(function.returns.size(), 2U);

    const auto &first = function.assignments[0];
    EXPECT_EQ(first.name, "alias");
    EXPECT_EQ(first.line, fixture.language == "go" ? 4 : 3);
    EXPECT_GT(first.column, 0);
    EXPECT_TRUE(first.branches.empty());
    ASSERT_TRUE(first.result_call.has_value());
    EXPECT_EQ(first.result_call->offset, function.calls[0].offset);
    EXPECT_EQ(first.result_call->end_offset, function.calls[0].end_offset);
    EXPECT_EQ(fixture.source.substr(first.result_call->offset,
                                    first.result_call->end_offset - first.result_call->offset),
              "label(title)");

    const auto &write = function.assignments[1];
    EXPECT_EQ(write.name, "alias");
    EXPECT_FALSE(write.result_call.has_value());
    ASSERT_EQ(write.branches.size(), 1U);
    const auto &if_arm = write.branches[0];
    EXPECT_EQ(if_arm.label, "if");
    EXPECT_GE(write.offset, if_arm.offset);
    EXPECT_LE(write.offset, if_arm.end_offset);

    const auto &sibling = function.calls[1];
    ASSERT_EQ(sibling.branches.size(), 1U);
    EXPECT_EQ(sibling.branches[0].label, "else");
    EXPECT_EQ(sibling.branches[0].control_offset, if_arm.control_offset);
    EXPECT_NE(sibling.branches[0].offset, if_arm.offset);
    EXPECT_GE(sibling.offset, sibling.branches[0].offset);

    const auto &early = function.returns[0];
    ASSERT_EQ(early.branches.size(), 1U);
    EXPECT_EQ(early.branches[0].offset, if_arm.offset);
    EXPECT_EQ(early.identifiers, (sq::Names{"alias"}));
    const auto &exit = function.returns[1];
    EXPECT_TRUE(exit.branches.empty());
    EXPECT_EQ(exit.identifiers, (sq::Names{"alias"}));
  }
}

TEST(LifecycleSyntax, TracesDirectReturnedCallsAndGoNamedResults) {
  const auto file = sq::parse_file("captions.ts", R"(
export const forward = (title: string) => label(title);
)",
                                   "typescript");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions[0];
  ASSERT_EQ(function.calls.size(), 1U);
  ASSERT_EQ(function.returns.size(), 1U);
  ASSERT_TRUE(function.returns[0].result_call.has_value());
  EXPECT_EQ(function.calls[0].offset, function.returns[0].result_call->offset);
  EXPECT_EQ(function.calls[0].end_offset, function.returns[0].result_call->end_offset);

  const auto go = sq::parse_file("captions.go", R"(
package captions
func forward(title string) (caption string) {
  caption = title
  return
}
)",
                                 "go");
  ASSERT_FALSE(go.has_errors);
  ASSERT_EQ(go.functions[0].returns.size(), 1U);
  EXPECT_EQ(go.functions[0].returns[0].identifiers, (sq::Names{"caption"}));
}

TEST(LifecycleSyntax, RustTailMatchArmsRemainSeparate) {
  const auto file = sq::parse_file("captions.rs", R"(
fn forward(title: &str, alternate: bool) -> &str {
    match alternate {
        true => label(title),
        false => title,
    }
}
)",
                                   "rust");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions.front();
  ASSERT_EQ(function.calls.size(), 1U);
  ASSERT_EQ(function.returns.size(), 2U);
  const auto &call = function.returns[0];
  const auto &plain = function.returns[1];
  ASSERT_TRUE(call.result_call.has_value());
  EXPECT_EQ(call.result_call->offset, function.calls[0].offset);
  EXPECT_EQ(plain.identifiers, (sq::Names{"title"}));
  ASSERT_EQ(call.branches.size(), 1U);
  ASSERT_EQ(plain.branches.size(), 1U);
  EXPECT_EQ(call.branches[0].control_offset, plain.branches[0].control_offset);
  EXPECT_NE(call.branches[0].offset, plain.branches[0].offset);
}

} // namespace
