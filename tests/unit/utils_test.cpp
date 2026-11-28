#include "scf.hpp"
#include "utils.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;

// scf.hpp declares format_scf, but the repository does not define it yet and
// write_output_file calls it. This test double lets utils.cpp link and makes the
// expected file contents predictable. Remove it once format_scf has a real
// definition that this test target links against.
std::string format_scf(Scf input) {
  return std::string(input.filename) + ":" + std::to_string(input.line_no) + ":" +
         std::string(input.fn_def) + "\n";
}

namespace {

class UtilsTest : public ::testing::Test {
protected:
  void SetUp() override {
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = fs::temp_directory_path() / "sourcequery-tests" / info->test_suite_name() /
            info->name();
    fs::remove_all(root_);
    fs::create_directories(root_);
  }

  void TearDown() override { fs::remove_all(root_); }

  void touch(const fs::path &relative) {
    fs::create_directories((root_ / relative).parent_path());
    std::ofstream(root_ / relative) << "x";
  }

  fs::path root_;
};

// walk_dir's entries are reduced to their filenames so these tests hold whether it
// returns bare filenames or full paths.
std::vector<std::string> sorted_filenames(const std::vector<std::string> &entries) {
  std::vector<std::string> names;
  for (const auto &entry : entries)
    names.push_back(fs::path(entry).filename().string());
  std::sort(names.begin(), names.end());
  return names;
}

std::string read_file(const fs::path &path) {
  std::ifstream in(path);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// ---------------------------------------------------------------------------
// walk_dir
// ---------------------------------------------------------------------------

using WalkDirTest = UtilsTest;

TEST_F(WalkDirTest, EmptyDirectoryYieldsNoFiles) {
  EXPECT_TRUE(walk_dir(root_.string()).empty());
}

TEST_F(WalkDirTest, ListsFilesInTheGivenDirectory) {
  touch("a.cpp");
  touch("b.hpp");

  EXPECT_EQ(sorted_filenames(walk_dir(root_.string())),
            (std::vector<std::string>{"a.cpp", "b.hpp"}));
}

TEST_F(WalkDirTest, RecursesIntoSubdirectoriesAndListsOnlyFiles) {
  touch("top.cpp");
  touch("sub/nested.cpp");
  touch("sub/deeper/deep.cpp");
  fs::create_directories(root_ / "sub" / "empty");

  EXPECT_EQ(sorted_filenames(walk_dir(root_.string())),
            (std::vector<std::string>{"deep.cpp", "nested.cpp", "top.cpp"}));
}

TEST_F(WalkDirTest, NonexistentDirectoryYieldsNoFilesWithoutThrowing) {
  std::vector<std::string> files;
  EXPECT_NO_THROW(files = walk_dir((root_ / "missing").string()));
  EXPECT_TRUE(files.empty());
}

// ---------------------------------------------------------------------------
// write_output_file
// ---------------------------------------------------------------------------

using WriteOutputFileTest = UtilsTest;

TEST_F(WriteOutputFileTest, WritesFormattedScfAndReturnsZero) {
  const fs::path out = root_ / "out.scf";
  const Scf scf{"main.cpp", 2, "int main()", {"malloc()", "new()", "delete()"}};

  EXPECT_EQ(write_output_file(scf, out.string()), 0);
  EXPECT_EQ(read_file(out), format_scf(scf));
}

TEST_F(WriteOutputFileTest, AppendsToAnExistingFile) {
  const fs::path out = root_ / "out.scf";
  std::ofstream(out) << "existing\n";
  const Scf first{"main.cpp", 2, "int main()", {}};
  const Scf second{"utils.cpp", 10, "void helper()", {"malloc()"}};

  ASSERT_EQ(write_output_file(first, out.string()), 0);
  ASSERT_EQ(write_output_file(second, out.string()), 0);

  EXPECT_EQ(read_file(out), "existing\n" + format_scf(first) + format_scf(second));
}

TEST_F(WriteOutputFileTest, ReturnsMinusOneWhenFileCannotBeOpened) {
  const fs::path out = root_ / "no-such-dir" / "out.scf";

  EXPECT_EQ(write_output_file(Scf{"main.cpp", 2, "int main()", {}}, out.string()), -1);
  EXPECT_FALSE(fs::exists(out));
}

} // namespace
