#include "cli.hpp"
#include "parser.hpp"
#include "sql.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>

namespace {
namespace fs = std::filesystem;

TEST(IdentifierStorage, PreservesEmptyLongAndMultibyteNamesAcrossCopies) {
  const sq::Identifiers none;
  EXPECT_TRUE(none.empty());
  EXPECT_FALSE(none.single());
  const sq::Identifiers one{u8"café"};
  EXPECT_TRUE(one.single());
  EXPECT_EQ(one.front(), u8"café");
  const std::string word(127, 'w');
  sq::Identifiers repeated{word};
  repeated.append(repeated.front());
  EXPECT_EQ(repeated, (sq::Names{word, word}));
  sq::Names expected{"", "label", std::string(127, 'x'), std::string(128, 'y'),
                     std::string(16384, 'z'), std::string("a\0b", 3), u8"café", "label"};
  sq::Identifiers names(expected);
  auto copy = names;
  names = {};
  EXPECT_FALSE(copy.single());
  EXPECT_EQ(copy, expected);
  copy.append("other");
  expected.emplace_back("other");
  EXPECT_EQ(copy, expected);
}

class NativeMemory : public testing::Test {
protected:
  void SetUp() override {
    root = fs::temp_directory_path() / "sourcequery-tests" / "memory" /
           testing::UnitTest::GetInstance()->current_test_info()->name();
    fs::remove_all(root);
    fs::create_directories(root);
  }

  void TearDown() override { fs::remove_all(root); }

  fs::path root;
};

TEST_F(NativeMemory, KeepsFullSqlArgumentAndExactNestedLifecycleSpan) {
  const std::string prefix = "decorate(title, '";
  const std::string argument = prefix + std::string(159 - prefix.size(), 'x') + u8"é" +
                               std::string(320, 'y') + "')";
  const std::string source = "function publish(title) { display(" + argument + "); }\n"
                             "function decorate(value, suffix) { return value; }\n";
  std::ofstream(root / "layout.js") << source;
  std::ostringstream warnings;
  auto files = sq::discover(root, warnings);
  ASSERT_TRUE(warnings.str().empty()) << warnings.str();
  ASSERT_EQ(files.size(), 1U);
  ASSERT_TRUE(files[0].argument_source);
  const std::weak_ptr<const std::string> snapshot = files[0].argument_source;
  // Index the discovered snapshot even if the file changes before SQL loading.
  std::ofstream(root / "layout.js") << "function replacement() {}";
  sq::QueryEngine engine(std::move(files));
  EXPECT_TRUE(snapshot.expired());
  const auto stored = engine.query(R"sql(
SELECT arguments.text FROM arguments JOIN calls ON calls.id = arguments.call_id
WHERE calls.callee = 'display'
)sql");
  ASSERT_EQ(stored.rows.size(), 1U);
  EXPECT_EQ(std::get<std::string>(stored.rows[0][0]), argument);

  const auto walk = engine.query("LIFECYCLE FROM 'layout.js' LINE 1 COLUMN 18");
  const auto preview = argument.substr(0, 159) + u8"…";
  const auto match = std::find_if(walk.rows.begin(), walk.rows.end(), [&](const auto &row) {
    return std::get<std::string>(row[4]) == "argument" &&
           std::get<std::string>(row[14]) == preview;
  });
  EXPECT_NE(match, walk.rows.end());
}

TEST_F(NativeMemory, LinksArgumentsWithKeywordsLongerThanTheLifecyclePreview) {
  const auto keyword = "caption_" + std::string(180, 'x');
  const auto caller = "from layout import display\n"
                      "def publish(title):\n"
                      "    return display(unused=0, " +
                      keyword + "=forward(title + '" + std::string(500, 'y') + "'))\n";
  const auto callee =
      "def display(*, unused, " + keyword + "):\n    return " + keyword + "\n";
  std::ofstream(root / "app.py") << caller;
  std::ofstream(root / "layout.py") << callee;
  std::ostringstream warnings;
  auto files = sq::discover(root, warnings);
  ASSERT_TRUE(warnings.str().empty()) << warnings.str();
  ASSERT_EQ(files.size(), 2U);
  ASSERT_TRUE(files[0].argument_source);
  sq::QueryEngine engine(std::move(files));
  const auto result = engine.query(R"sql(
SELECT parameters.name, argument_links.status
FROM arguments
JOIN argument_links ON argument_links.argument_id = arguments.id
JOIN parameters ON parameters.id = argument_links.target_parameter_id
WHERE arguments.position = 2
)sql");
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(std::get<std::string>(result.rows[0][0]), keyword);
  EXPECT_EQ(std::get<std::string>(result.rows[0][1]), "resolved");
}

TEST_F(NativeMemory, PreservesLongArgumentsWithTextDifferentFromTheSource) {
  const std::string literal = "'" + std::string(1024, 'x') + "'";
  auto source = "function page() { outer(middle(inner(" + literal + "))); }";
  auto file = sq::parse_file("page.js", source, "javascript");
  auto &argument = file.functions.at(0).calls.at(2).arguments.at(0);
  ASSERT_EQ(argument.text, literal);
  const std::string generated = "'" + std::string(1024, 'y') + "'";
  argument.text = generated;
  sq::share_argument_source(file, source);
  ASSERT_TRUE(file.argument_source);
  EXPECT_EQ(argument.original_text_length, 0U);

  sq::QueryEngine engine({std::move(file)});
  const auto result = engine.query(R"sql(
SELECT arguments.text FROM arguments JOIN calls ON calls.id = arguments.call_id
WHERE calls.callee = 'inner'
)sql");
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(std::get<std::string>(result.rows[0][0]), generated);
}
} // namespace
