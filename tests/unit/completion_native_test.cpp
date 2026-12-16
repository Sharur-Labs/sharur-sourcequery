#include "completion.hpp"
#include "parser.hpp"

#include <gtest/gtest.h>

namespace {
using sq::Bindings;
using sq::Names;
using sq::QueryEngine;

Names replacements(std::string_view input, const QueryEngine *engine = nullptr,
                   const Bindings &bindings = {}) {
  Names result;
  for (const auto &item : sq::complete(input, input.size(), engine, bindings).suggestions) {
    result.push_back(item.replacement);
  }
  return result;
}

TEST(NativeCompletion, SuggestsKeywordsAtTheCurrentGrammarPosition) {
  EXPECT_EQ(replacements("loc"), Names{"LOCATE"});
  EXPECT_EQ(replacements("CALL f"), Names{"FROM"});
  EXPECT_EQ(replacements("CALLS t"), Names{"TO"});
  EXPECT_EQ(replacements("TRACE\n/* comment */ Pa"), Names{"PARAMETER"});
  EXPECT_EQ(replacements("TRACE PARAMETER 'a' FI"), Names{"FILE"});
  EXPECT_TRUE(replacements("TRACE PARAMETER 'a' D").empty());
  EXPECT_TRUE(replacements("TRACE PARAMETER 'a' L").empty());
  EXPECT_TRUE(replacements("TRACE PARAMETER 'a' TO 'draw' ").empty());
  EXPECT_TRUE(replacements("TRACE PARAMETER 'a' DEPTH 2 T").empty());
  EXPECT_EQ(replacements("LIFECYCLE FROM 'app.js' LINE 2 C"), Names{"COLUMN"});
  EXPECT_EQ(replacements("LIFECYCLE FROM 'app.js' LINE 2 COLUMN 3 TO 'next.js' L"), Names{"LINE"});
  EXPECT_EQ(replacements("LOCATE ':path' L"), Names{"LINE"});
  EXPECT_EQ(replacements("LOCATE :path L"), Names{"LINE"});
  EXPECT_EQ(replacements("OVERVIEW S"), Names{"SUMMARY"});
  EXPECT_EQ(replacements("OVERVIEW L"), (Names{"LANGUAGE", "LIMIT"}));
  EXPECT_EQ(replacements("OVERVIEW LANGUAGE 'python' F"), Names{"FILE"});
  EXPECT_EQ(replacements("OVERVIEW LIMIT 10 O"), Names{"OFFSET"});
  EXPECT_TRUE(replacements("OVERVIEW FILE 'app.py' O").empty());
}

TEST(NativeCompletion, UsesCurrentStatementAndLeavesCommentsAlone) {
  EXPECT_EQ(replacements("SELECT 'text; --';\n-- doc\n  LO"), Names{"LOCATE"});
  EXPECT_EQ(replacements("SELECT \"text;\"; CALLS T"), Names{"TO"});
  EXPECT_TRUE(replacements("SELECT 1; /* LOC").empty());
  EXPECT_TRUE(replacements("SELECT 1; -- LOC").empty());
  EXPECT_TRUE(replacements("SELECT 'text; LOC").empty());
  EXPECT_TRUE(replacements("SELECT * FROM ").empty());
}

TEST(NativeCompletion, SuggestsGraphClausesAndBindingsAtTheirGrammarPositions) {
  QueryEngine engine({sq::parse_file("src/view.js", "function render() {}", "javascript")});
  const Bindings bindings = {{"path", std::string("src/view.js")}, {"page", std::int64_t{2}}};
  EXPECT_EQ(replacements("gr"), Names{"GRAPH"});
  EXPECT_EQ(replacements("GRAPH "), (Names{"FILES", "FUNCTIONS", "CALLS", "LIMIT", "JSON"}));
  EXPECT_EQ(replacements("GRAPH FUNCTIONS FI"), Names{"FILE"});
  EXPECT_EQ(replacements("GRAPH FUNCTIONS FILE 'src/", &engine), Names{"'src/view.js'"});
  EXPECT_EQ(replacements("GRAPH FUNCTIONS FILE :pa", &engine, bindings), Names{":path"});
  EXPECT_EQ(replacements("GRAPH CALLS F"), Names{"FROM"});
  EXPECT_EQ(replacements("GRAPH CALLS TO 1 H"), Names{"HOPS"});
  EXPECT_EQ(replacements("GRAPH CALLS ar"), Names{"AROUND"});
  EXPECT_EQ(replacements("GRAPH CALLS AROUND :pa", nullptr, bindings), Names{":page"});
  EXPECT_EQ(replacements("GRAPH CALLS AROUND 1 H"), Names{"HOPS"});
  EXPECT_EQ(replacements("GRAPH CALLS AROUND 1 HOPS 2 LIMIT 3 J"), Names{"JSON"});
  EXPECT_EQ(replacements("GRAPH CALLS FROM :page L"), Names{"LIMIT"});
  EXPECT_EQ(replacements("GRAPH CALLS FROM :pa", nullptr, bindings), Names{":page"});
  EXPECT_TRUE(replacements("GRAPH CALLS HO").empty());
  EXPECT_TRUE(replacements("GRAPH FILES O").empty());
  EXPECT_EQ(replacements("GRAPH FILES LIMIT :page O"), Names{"OFFSET"});
  EXPECT_EQ(replacements("GRAPH FILES LIMIT 1 OFFSET 2 j"), Names{"JSON"});
  EXPECT_TRUE(replacements("GRAPH FILES JSON ").empty());
}

TEST(NativeCompletion, CompletesContextualNamesAndQuotesValues) {
  QueryEngine engine({sq::parse_file("src/renderer's;demo.js",
                                    "function greet(person) { screen.draw(person); }", "javascript"),
                      sq::parse_file("src/math.py", "def calculate(value):\n    return value\n",
                                     "python")});
  EXPECT_EQ(replacements("TRACE PARAMETER pe", &engine), Names{"'person'"});
  EXPECT_EQ(replacements("TRACE PARAMETER 'person' IN gr", &engine), Names{"'greet'"});
  EXPECT_EQ(replacements("CALL FROM gr", &engine), Names{"'greet'"});
  EXPECT_EQ(replacements("CALLS TO screen.dr", &engine), Names{"'screen.draw'"});
  EXPECT_EQ(replacements("DEFINITIONS cal", &engine), Names{"'calculate'"});
  EXPECT_EQ(replacements("OVERVIEW LANGUAGE j", &engine), Names{"'javascript'"});
  EXPECT_TRUE(replacements("DEFINITIONS Gr", &engine).empty());
  EXPECT_EQ(replacements("LOCATE 'src/renderer''", &engine), Names{"'src/renderer''s;demo.js'"});
  EXPECT_EQ(replacements("LOCATE 'per", &engine), Names{"'person'"});
  EXPECT_EQ(replacements("LOCATE ':per", &engine), Names{"':person'"});

  std::string line = "LOCATE 'src/renZZZ' LINE 1;";
  const auto result = sq::complete(line, line.find("ZZZ"), &engine);
  ASSERT_EQ(result.suggestions.size(), 1U);
  EXPECT_EQ(result.suggestions[0].display, "src/renderer's;demo.js");
  EXPECT_EQ(result.replace_begin, line.find('\''));
  EXPECT_EQ(result.replace_end, line.rfind('\'') + 1);
  line.replace(result.replace_begin, result.replace_end - result.replace_begin,
               result.suggestions[0].replacement);
  EXPECT_EQ(engine.query(line).rows.size(), 1U);
}

TEST(NativeCompletion, SuggestsDotCommandsAndTextBindings) {
  const Bindings bindings = {{"path", std::string("a.js")}, {"page", std::int64_t{2}}};
  EXPECT_EQ(replacements("  .re"), Names{".reload"});
  EXPECT_EQ(replacements(".format c"), Names{"classic"});
  EXPECT_EQ(replacements(".unset pa", nullptr, bindings), (Names{"page", "path"}));
  EXPECT_EQ(replacements("LOCATE :pa", nullptr, bindings), Names{":path"});
  EXPECT_TRUE(replacements("LOCATE ':pa", nullptr, bindings).empty());
  EXPECT_TRUE(replacements("LOCATE 'a.js' LINE :pa", nullptr, bindings).empty());
  EXPECT_TRUE(replacements(".RE").empty());
}

TEST(NativeCompletion, RejectsUnsafeCandidatesAndHandlesUtf8ByteOffsets) {
  QueryEngine engine({{"bad\033[2J.js", "javascript", {}, false, {}, {}},
                      {"bad\nname.js", "javascript", {}, false, {}, {}},
                      {"bad\xe2\x80\xaename.js", "javascript", {}, false, {}, {}},
                      {"bad\xff.js", "javascript", {}, false, {}, {}},
                      {"badminton.js", "javascript", {}, false, {}, {}},
                      {"日本語.js", "javascript", {}, false, {}, {}}});
  EXPECT_EQ(replacements("LOCATE bad", &engine), Names{"'badminton.js'"});
  EXPECT_EQ(replacements("LOCATE '日", &engine), Names{"'日本語.js'"});
  const std::string line = "LOCATE '日本語.js' LINE 1;";
  EXPECT_TRUE(sq::complete(line, line.find("日") + 1, &engine).suggestions.empty());
  const auto result = sq::complete(line, line.find("本"), &engine);
  ASSERT_EQ(result.suggestions.size(), 1U);
  EXPECT_EQ(result.replace_begin, line.find('\''));
  EXPECT_EQ(result.replace_end, line.rfind('\'') + 1);
}

TEST(NativeCompletion, CapsResultsAndSeeksPastRepeatedNames) {
  std::string source = "function main() {\n";
  for (int i = 0; i < 1000; ++i) {
    source += "draw();\n";
  }
  for (int i = 0; i < 100; ++i) {
    source += "draw" + std::to_string(100 + i) + "();\n";
  }
  source += "print();\n}\n";
  QueryEngine engine({sq::parse_file("draw.js", source, "javascript")});
  auto reader = engine.reader();
  const std::string_view broad = "CALLS TO ";
  const auto matches = sq::complete(broad, broad.size(), reader.get());
  ASSERT_EQ(matches.suggestions.size(), 32U);
  EXPECT_TRUE(matches.incomplete);
  EXPECT_EQ(matches.suggestions.front().replacement, "'draw'");
  EXPECT_EQ(matches.suggestions[1].replacement, "'draw100'");

  const std::string_view narrow = "CALLS TO pr";
  const auto exact = sq::complete(narrow, narrow.size(), reader.get());
  ASSERT_EQ(exact.suggestions.size(), 1U);
  EXPECT_FALSE(exact.incomplete);
  EXPECT_EQ(exact.suggestions.front().replacement, "'print'");
}
} // namespace
