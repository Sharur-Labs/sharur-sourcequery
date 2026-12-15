#include "native/cli.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace {
TEST(Discovery, PreservesSourceAndDiagnosticOrderAcrossWorkers) {
  namespace fs = std::filesystem;
  const auto root = fs::temp_directory_path() / "sourcequery-tests" / "parallel-discovery";
  fs::create_directories(root / "a");
  std::ofstream(root / "a.js") << "function fromRoot() {}";
  std::ofstream(root / "a" / "z.js") << "function fromChild() {}";
  for (int i = 299; i >= 100; --i) {
    std::ofstream stream(root / ("f" + std::to_string(i) + ".py"));
    if (i == 223 || i == 144) {
      stream << static_cast<char>(0xff);
    } else {
      stream << "def entry" << i << "(): pass\n";
    }
  }
  std::ostringstream warnings;
  const auto files = sq::discover(root, warnings);
  fs::remove_all(root);
  ASSERT_EQ(files.size(), 200U);
  EXPECT_EQ(files[0].path, "a/z.js");
  EXPECT_EQ(files[1].path, "a.js");
  std::size_t position = 2;
  for (int i = 100; i < 300; ++i) {
    if (i != 144 && i != 223) {
      const auto &file = files.at(position++);
      EXPECT_EQ(file.path, "f" + std::to_string(i) + ".py");
      ASSERT_EQ(file.functions.size(), 1U);
      EXPECT_EQ(file.functions[0].name, "entry" + std::to_string(i));
    }
  }
  EXPECT_EQ(warnings.str(), "warning: skipping f144.py: source is not UTF-8\n"
                            "warning: skipping f223.py: source is not UTF-8\n");
}
} // namespace
