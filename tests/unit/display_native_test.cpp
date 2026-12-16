#include "native/cli.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;

TEST(NativeDisplay, EscapesControlsAndTruncatesAtCodePointBoundaries) {
  using sq::detail::display_text;
  EXPECT_EQ(display_text({}, 0), "");
  EXPECT_EQ(display_text("abc", 0), "…");
  EXPECT_EQ(display_text("abc", 2), "a…");
  EXPECT_EQ(display_text("abc", 3), "abc");
  EXPECT_EQ(display_text("é文", 2), "é文");
  EXPECT_EQ(display_text("é文a", 2), "é…");
  EXPECT_EQ(display_text("é\u202e", 7), R"(é\u202e)");
  EXPECT_EQ(display_text("é\u202ef", 7), "é…");
  EXPECT_EQ(display_text("A\x7f"), R"(A\x7f)");
  EXPECT_EQ(display_text(std::string_view("a\0\xff", 3)), R"(a\x00\xff)");
}

class DisplayTable : public ::testing::Test {
protected:
  void SetUp() override {
    root_ = fs::temp_directory_path() / "sourcequery-tests" / "display" /
            ::testing::UnitTest::GetInstance()->current_test_info()->name();
    fs::create_directories(root_);
  }

  void TearDown() override { fs::remove_all(root_); }

  std::string query(std::string statement) const {
    std::vector<std::string> arguments{"sourcequery", root_.string(), "-q", std::move(statement)};
    std::vector<char *> argv;
    for (auto &argument : arguments) {
      argv.push_back(argument.data());
    }
    std::istringstream input;
    std::ostringstream output, errors;
    EXPECT_EQ(sq::run(static_cast<int>(argv.size()), argv.data(), input, output, errors), 0)
        << errors.str();
    EXPECT_TRUE(errors.str().empty());
    return output.str();
  }

  fs::path root_;
};

TEST_F(DisplayTable, AlignsMixedTextNumericAndBlobCells) {
  EXPECT_EQ(query("SELECT char(233) AS text, 3 AS val, x'0102' AS blob "
                  "UNION ALL SELECT char(1)||'X', -4.5, NULL"),
            "text   val   blob\n"
            "-----  ----  -------\n"
            "é      3     X'0102'\n"
            "\\x01X  -4.5  NULL\n");
}

TEST_F(DisplayTable, PreservesLongOverviewCellsAndCapsPadding) {
  const std::string name(140, 'a');
  std::ofstream(root_ / "sample.js") << "function " << name << "(x) {}\nfunction z(y) {}";
  const auto output = query("OVERVIEW");
  EXPECT_NE(output.find(name + "  (x)\n"), std::string::npos);
  EXPECT_NE(output.find("z" + std::string(121, ' ') + "(y)\n"), std::string::npos);
  EXPECT_EQ(query("SELECT name FROM functions WHERE line = 1"),
            "name\n" + std::string(120, '-') +
                "\n" + std::string(119, 'a') + "…\n");
}
} // namespace
