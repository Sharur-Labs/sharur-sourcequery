#include "native/rules.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <string_view>

namespace {
TEST(RuleSyntax, PreservesStandaloneRules) {
  const auto rules = sq::parse_rules(R"(
-- Label a definition or a TRACE row selected by the query.
RULE 'definition' WHEN DEFINITION = 'present' EMIT 'Start here';
RULE 'handoff' WHEN BUILTIN = 'TRACE' AND HOP <= 2 AND FANOUT >= 1
  AND FUNCTION = 'present' AND CALLEE = 'show' AND STATUS = 'terminal'
  AND CROSSES_MODULE = FALSE EMIT 'It''s a handoff';
)",
                                     "navigation.sq");
  ASSERT_EQ(rules.size(), 2U);
  EXPECT_TRUE(rules[0].then.empty());
  EXPECT_TRUE(rules[1].then.empty());
  EXPECT_EQ(rules[1].message, "It's a handoff");

  sq::RuleFacts definition{sq::Builtin::definitions, {}, {}, {}, "present", {}, {}, {}, {}, {}};
  EXPECT_TRUE(sq::rule_matches(rules[0], definition));
  definition.builtin = sq::Builtin::calls_from;
  EXPECT_FALSE(sq::rule_matches(rules[0], definition));

  sq::RuleFacts trace{sq::Builtin::trace, 2, 1, "terminal", "present", "show", false, {}, {}, {}};
  EXPECT_TRUE(sq::rule_matches(rules[1], trace));
  trace.crosses_module.reset();
  EXPECT_FALSE(sq::rule_matches(rules[1], trace));
}

TEST(RuleSyntax, ParsesSeparateConditionGroupsInOrder) {
  const auto rules = sq::parse_rules(R"(
rUlE 'caption route' wHeN KIND = 'parameter' aNd BUILTIN = 'LIFECYCLE' AND HOP = 0
  tHeN KIND = 'assignment' AND HOP >= 1 /* follow the alias */
  THEN KIND = 'return' AND PATH = 'ui/caption.ts'
  eMiT 'Read the returned caption';
RULE 'caption handoff' WHEN BUILTIN = 'TRACE' AND CALLEE = 'present'
  THEN CALLEE = 'formatCaption' EMIT 'Follow the caption into the formatter';
)",
                                     "navigation.sq");
  ASSERT_EQ(rules.size(), 2U);
  const auto &rule = rules.front();
  ASSERT_EQ(rule.then.size(), 2U);
  EXPECT_EQ(rule.name, "caption route");
  EXPECT_EQ(rule.message, "Read the returned caption");
  EXPECT_EQ(rule.builtin, sq::Builtin::lifecycle);
  EXPECT_FALSE(rule.then[0].builtin);
  EXPECT_FALSE(rule.then[1].builtin);

  sq::RuleFacts facts{sq::Builtin::lifecycle, 0, {}, {}, {}, {}, {}, "parameter", {}, {}};
  EXPECT_TRUE(sq::rule_matches(rule, facts));
  EXPECT_FALSE(sq::rule_matches(rule.then[0], facts));
  facts.kind = "assignment";
  EXPECT_FALSE(sq::rule_matches(rule.then[0], facts));
  facts.hop = 1;
  EXPECT_TRUE(sq::rule_matches(rule.then[0], facts));
  EXPECT_FALSE(sq::rule_matches(rule, facts));
  facts.kind = "return";
  EXPECT_FALSE(sq::rule_matches(rule.then[1], facts));
  facts.path = "ui/caption.ts";
  EXPECT_TRUE(sq::rule_matches(rule.then[1], facts));
  facts.builtin = sq::Builtin::trace;
  EXPECT_FALSE(sq::rule_matches(rule.then[1], facts));

  const auto &trace = rules[1];
  ASSERT_EQ(trace.then.size(), 1U);
  facts.callee = "present";
  EXPECT_TRUE(sq::rule_matches(trace, facts));
  facts.callee = "formatCaption";
  EXPECT_TRUE(sq::rule_matches(trace.then[0], facts));
}

TEST(RuleSyntax, MatchesExactInputAndPath) {
  const auto rules = sq::parse_rules("RULE 'caption' WHEN INPUT = 'title' AND "
                                     "FUNCTION = 'present' AND PATH = 'ui/caption.ts' "
                                     "EMIT 'The display title';",
                                     "navigation.sq");
  ASSERT_EQ(rules.size(), 1U);
  const auto &rule = rules.front();
  EXPECT_TRUE(rule.then.empty());
  sq::RuleFacts facts{sq::Builtin::locate, {}, {}, {}, "present", {}, {}, {}, "title",
                      "ui/caption.ts"};
  for (const auto builtin : {sq::Builtin::trace, sq::Builtin::lifecycle, sq::Builtin::locate}) {
    facts.builtin = builtin;
    EXPECT_TRUE(sq::rule_matches(rule, facts));
  }
  facts.function = "other";
  EXPECT_FALSE(sq::rule_matches(rule, facts));
  facts.function = "present";
  facts.path = "caption.ts";
  EXPECT_FALSE(sq::rule_matches(rule, facts));
  facts.path = "ui/caption.ts";
  facts.input = "Title";
  EXPECT_FALSE(sq::rule_matches(rule, facts));
  facts.input = {};
  EXPECT_FALSE(sq::rule_matches(rule, facts));
  facts.input = "title";
  facts.builtin = sq::Builtin::definitions;
  EXPECT_FALSE(sq::rule_matches(rule, facts));
}

TEST(RuleSyntax, AsteriskMatchesAnyPresentInput) {
  const auto rules = sq::parse_rules(R"(
RULE 'interface' WHEN INPUT = '*' AND FUNCTION = 'present' AND PATH = 'ui/caption.ts'
  EMIT 'Review this input';
RULE 'literal path' WHEN INPUT = '*' AND PATH = '*' EMIT 'Open the file';
)",
                                     "navigation.sq");
  ASSERT_EQ(rules.size(), 2U);
  sq::RuleFacts facts{sq::Builtin::locate, {}, {}, {}, "present", {}, {}, {}, "title",
                      "ui/caption.ts"};
  EXPECT_TRUE(sq::rule_matches(rules[0], facts));
  EXPECT_FALSE(sq::rule_matches(rules[1], facts));
  facts.input = "description";
  EXPECT_TRUE(sq::rule_matches(rules[0], facts));
  facts.input = {};
  EXPECT_FALSE(sq::rule_matches(rules[0], facts));
  facts.input = "description";
  facts.path = "other/caption.ts";
  EXPECT_FALSE(sq::rule_matches(rules[0], facts));
}

TEST(RuleSyntax, RejectsInvalidConditionGroups) {
  for (const std::string_view conditions : {
           "HOP = 1 THEN HOP = 2",
           "BUILTIN = 'LOCATE' THEN FUNCTION = 'present'",
           "BUILTIN = 'TRACE' THEN BUILTIN = 'TRACE'",
           "BUILTIN = 'TRACE' THEN",
           "BUILTIN = 'TRACE' THEN THEN HOP = 2",
           "BUILTIN = 'TRACE' AND THEN HOP = 2",
           "BUILTIN = 'TRACE' THEN HOP = 2 AND",
           "BUILTIN = 'TRACE' THEN HOP = 2 AND HOP = 3",
           "BUILTIN = 'TRACE' AND HOP = 1 AND HOP = 2",
           "BUILTIN = 'TRACE' AND INPUT = 'title' THEN HOP = 2",
           "BUILTIN = 'LIFECYCLE' THEN INPUT = 'title'",
           "INPUT = 'title' AND BUILTIN = 'DEFINITIONS'",
           "BUILTIN = 'TRACE' THEN KIND = 'return'",
           "KIND = 'return' AND BUILTIN = 'TRACE'",
           "KIND = return",
           "INPUT >= 'title'",
           "PATH = ''",
       }) {
    SCOPED_TRACE(conditions);
    const auto source = "RULE 'navigation' WHEN " + std::string(conditions) + " EMIT 'Open it';";
    EXPECT_THROW(sq::parse_rules(source, "navigation.sq"), std::invalid_argument);
  }
}

TEST(RuleSyntax, ReportsLocationOfMalformedContinuation) {
  try {
    sq::parse_rules("RULE 'caption route' WHEN BUILTIN = 'TRACE'\n"
                    "  THEN CALLEE = 'present' AND\n"
                    "  EMIT 'Read the caption';\n",
                    "navigation.sq");
    FAIL() << "expected an invalid rule";
  } catch (const std::invalid_argument &error) {
    EXPECT_EQ(std::string_view(error.what()).find("navigation.sq:3:3: "), 0U);
  }
}
} // namespace
