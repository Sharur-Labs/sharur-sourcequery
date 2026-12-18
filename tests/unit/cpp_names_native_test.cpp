#include "flow.hpp"
#include "parser.hpp"

#include <gtest/gtest.h>

namespace {
TEST(CppNamesNative, ResolvesDirectTemplateCallsWithWrittenSpelling) {
  const std::vector files{sq::parse_file("cards.cpp", R"cpp(
namespace studio {
template <typename T> struct Palette {};
template <typename T> void paint(int color) {}
void render(int value) {
  paint<studio::Palette<int>>(value);
  ::studio::paint<int>(value);
  (studio::paint<int>)(value);
  foreign::paint<int>(value);
}
}
)cpp", "cpp")};
  ASSERT_FALSE(files.front().has_errors);
  ASSERT_EQ(files.front().functions.size(), 2U);
  const auto &definition = files.front().functions[0];
  const auto &calls = files.front().functions[1].calls;
  ASSERT_EQ(calls.size(), 4U);
  EXPECT_EQ(calls[0].callee, "paint<studio::Palette<int>>");
  EXPECT_EQ(calls[1].callee, "::studio::paint<int>");
  EXPECT_EQ(calls[2].callee, "(studio::paint<int>)");
  EXPECT_EQ(calls[3].callee, "foreign::paint<int>");
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 4U);
  for (std::size_t index = 0; index < 3; ++index) {
    EXPECT_EQ(links[index].target, &definition.parameters.front());
  }
  EXPECT_EQ(links[3].target, nullptr);
}

TEST(CppNamesNative, KeepsTemplateOverloadsAmbiguous) {
  const std::vector files{sq::parse_file("boxes.cpp", R"cpp(
template <typename T> void paint(T color) {}
template <typename T> void paint(T *color) {}
void render(int value) { paint<int>(value); }
)cpp", "cpp")};
  ASSERT_FALSE(files.front().has_errors);
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 1U);
  EXPECT_EQ(links[0].target, nullptr);
  EXPECT_EQ(links[0].status, "ambiguous");
}

TEST(CppNamesNative, DoesNotResolveTemplateIdsToAnOrdinaryOverload) {
  const std::vector files{sq::parse_file("colors.cpp", R"cpp(
template <typename T> void paint(T color);
void paint(int color) {}
void render(int value) { paint<int>(value); paint(value); }
)cpp", "cpp")};
  ASSERT_FALSE(files.front().has_errors);
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 2U);
  EXPECT_EQ(links[0].target, nullptr);
  EXPECT_EQ(links[1].target, &files.front().functions[0].parameters.front());
}

TEST(CppNamesNative, KeepsCastsAndTemplateOwnersUnsupported) {
  const std::vector files{sq::parse_file("boxes.cpp", R"cpp(
template <typename BoxType> struct Box {
  template <typename T> static void paint(T color) {}
};
void render(int value) {
  Box<int>::paint<int>(value);
  static_cast<float>(value);
}
)cpp", "cpp")};
  ASSERT_FALSE(files.front().has_errors);
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 2U);
  for (const auto &link : links) {
    EXPECT_EQ(link.target, nullptr);
    EXPECT_EQ(link.status, "unsupported");
  }
}

TEST(CppNamesNative, ResolvesUsingDeclarationsOnlyInsideTheirVisibleScope) {
  const std::vector files{
      sq::parse_file("studio.hpp", R"cpp(
namespace studio::detail {
void paint(int color) {}
void trim(int edge) {}
}
namespace studio::other { void paint(int shade) {} }
)cpp", "cpp"),
      sq::parse_file("studio.cpp", R"cpp(
namespace studio {
namespace {
void before(int value) { paint(value); }
using detail::paint;
using namespace detail;
void after(int value) { paint(value); trim(value); }
void shadowed(void (*paint)(int), int value) { paint(value); }
using other::paint;
void conflict(int value) { paint(value); }
}
namespace sibling { void unrelated(int value) { paint(value); } }
}
)cpp", "cpp"),
  };
  ASSERT_FALSE(files[0].has_errors);
  ASSERT_FALSE(files[1].has_errors);
  EXPECT_EQ(files[1].functions[1].calls[0].callee, "paint");
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 6U);
  EXPECT_EQ(links[0].target, nullptr);
  EXPECT_EQ(links[1].target, &files[0].functions[0].parameters.front());
  EXPECT_EQ(links[2].target, nullptr);
  EXPECT_EQ(links[3].target, nullptr);
  EXPECT_EQ(links[4].target, nullptr);
  EXPECT_EQ(links[5].target, nullptr);
}

TEST(CppNamesNative, AnchorsUsingDeclarationsToTheDeclaringNamespace) {
  const std::vector files{sq::parse_file("layout.cpp", R"cpp(
namespace outer { void trim(int edge) {} }
using outer::trim;
namespace studio {
namespace detail { void paint(int shade) {} }
using detail::paint;
namespace outer { void trim(int wrong) {} }
class Gallery {
  struct detail { static void paint(int other) {} };
  void show(int color) { paint(color); }
  void finish(int color);
};
}
void studio::Gallery::finish(int color) { trim(color); }
)cpp", "cpp")};
  ASSERT_FALSE(files.front().has_errors);
  const auto &functions = files.front().functions;
  ASSERT_EQ(functions.size(), 6U);
  ASSERT_EQ(functions[4].calls.size(), 1U);
  const auto &call = functions[4].calls.front();
  ASSERT_GT(call.cpp_name, 0U);
  ASSERT_LE(call.cpp_name, files.front().cpp_call_names.size());
  EXPECT_EQ(files.front().cpp_call_names[call.cpp_name - 1], "::studio::detail::paint");
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 2U);
  EXPECT_EQ(links[0].target, &functions[1].parameters.front());
  EXPECT_EQ(links[1].target, &functions[0].parameters.front());
}
} // namespace
