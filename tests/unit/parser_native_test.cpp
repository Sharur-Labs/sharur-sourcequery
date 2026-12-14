#include "parser.hpp"

#include <gtest/gtest.h>
#include <stdexcept>
#include <utility>

namespace {
TEST(NativeParser, RecognizesMixedCaseExtensionsAndIgnoresDirectoryDots) {
  EXPECT_EQ(sq::language_for("app/UI.TSX"), "tsx");
  EXPECT_EQ(sq::language_for("lib/example.h"), "cpp");
  EXPECT_EQ(sq::language_for("src/test.C++"), "cpp");
  EXPECT_EQ(sq::language_for("src/feature.spec.mts"), "typescript");
  EXPECT_EQ(sq::language_for("parts/index.mjs"), "javascript");
  EXPECT_TRUE(sq::language_for("templates.py/readme").empty());
  EXPECT_TRUE(sq::language_for("template.rs.bak").empty());
  EXPECT_TRUE(sq::language_for("README").empty());
}

TEST(NativeParser, DispatchesAllGrammarsAndOwnsExtractedData) {
  const std::pair<std::string, std::string> sources[] = {
      {"example.py", "def greet(name):\n    show(name)\n"},
      {"example.js", "function greet(name) { show(name); }"},
      {"example.ts", "function greet(name: string) { show(name); }"},
      {"example.tsx", "function greet(name: string) { return <b>{show(name)}</b>; }"},
      {"example.c", "void greet(int name) { show(name); }"},
      {"example.cpp", "void greet(const int &name) { show(name); }"},
      {"example.rs", "fn greet(name: i32) { show(name); }"},
      {"example.go", "package demo\nfunc greet(name string) { show(name) }\n"},
  };
  for (const auto &[path, source] : sources) {
    SCOPED_TRACE(path);
    const auto file = sq::parse_file(path, std::string(source), sq::language_for(path));
    EXPECT_FALSE(file.has_errors);
    ASSERT_EQ(file.functions.size(), 1U);
    const auto &function = file.functions.front();
    EXPECT_EQ(function.name, "greet");
    ASSERT_EQ(function.parameters.size(), 1U);
    EXPECT_EQ(function.parameters.front().name, "name");
    ASSERT_EQ(function.calls.size(), 1U);
    EXPECT_EQ(function.calls.front().callee, "show");
    ASSERT_EQ(function.calls.front().arguments.size(), 1U);
    EXPECT_EQ(function.calls.front().arguments.front().text, "name");
  }
}

TEST(NativeParser, ReportsPartialSyntaxWithoutContaminatingFollowingFiles) {
  const auto partial = sq::parse_file("draft.py", "def show(name): pass\ndef broken(", "python");
  EXPECT_TRUE(partial.has_errors);
  ASSERT_FALSE(partial.functions.empty());
  EXPECT_EQ(partial.functions.front().name, "show");
  const auto empty = sq::parse_file("empty.py", {}, "python");
  EXPECT_FALSE(empty.has_errors);
  EXPECT_TRUE(empty.functions.empty());
  EXPECT_THROW(sq::parse_file("other", {}, "unknown"), std::invalid_argument);
}
} // namespace
