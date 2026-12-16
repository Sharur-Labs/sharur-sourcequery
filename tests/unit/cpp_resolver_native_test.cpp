#include "flow.hpp"
#include "parser.hpp"

#include <gtest/gtest.h>

namespace {
sq::SourceFile parse_cpp(std::string path, std::string_view text) {
  auto file = sq::parse_file(std::move(path), text, "cpp");
  EXPECT_FALSE(file.has_errors) << file.path;
  return file;
}

TEST(NativeCppLinks, ResolvesTypedReceiversAndOutOfLineMembersAcrossFiles) {
  const std::vector files{
      parse_cpp("paint.hpp", R"(namespace ui {
struct Painter {
  void paint(int color);
  void repaint(int color);
  static void shade(int color);
};
})"),
      parse_cpp("paint.cpp", R"(#include "paint.hpp"
void ui::Painter::paint(int color) {}
void ui::Painter::repaint(int color) {
  paint(color);
  this->paint(color);
  Painter::paint(color);
}
void ui::Painter::shade(int color) {})"),
      parse_cpp("render.cpp", R"(#include "paint.hpp"
void render(ui::Painter &brush, ::ui::Painter *pointer, int color) {
  ui::Painter local;
  brush . paint(color);
  pointer->paint(color);
  local.paint(color);
  ::ui::Painter::shade(color);
})"),
  };
  ASSERT_EQ(files[1].functions.size(), 3U);
  ASSERT_EQ(files[2].functions.size(), 1U);
  ASSERT_EQ(files[2].functions[0].calls.size(), 4U);
  EXPECT_EQ(files[2].functions[0].calls[0].callee, "brush . paint");
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 7U);
  for (std::size_t index = 0; index < 6; ++index) {
    EXPECT_EQ(result[index].target, &files[1].functions[0].parameters[0]) << index;
  }
  EXPECT_EQ(result[6].target, &files[1].functions[2].parameters[0]);
}

TEST(NativeCppLinks, FinalClassFixesTheTargetOfAnOverriddenMethod) {
  const std::vector files{
      parse_cpp("canvas.hpp", R"(struct Widget { virtual void press(int x) {} };
struct Canvas final : Widget {
  void press(int x) override;
  void click(int x);
};)"),
      parse_cpp("canvas.cpp", R"(#include "canvas.hpp"
void Canvas::press(int x) {}
void Canvas::click(int x) { press(x); }
void show(Widget &widget, int x) { widget.press(x); })"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 2U);
  EXPECT_EQ(result[0].target, &files[1].functions[0].parameters[0]);
  EXPECT_EQ(result[1].target, nullptr);
}

TEST(NativeCppLinks, FollowsVirtualDeclarationsAcrossHeadersWithoutOverrideKeyword) {
  const std::vector files{
      parse_cpp("base.hpp", "namespace ui { struct Widget { virtual void press(int x) {} }; }"),
      parse_cpp("canvas.hpp", R"(#include "base.hpp"
namespace ui {
struct Layer : Widget {};
struct Canvas : Layer { void press(int x); };
struct Child : Canvas { void press(int x) override {} };
struct Fixed final : Layer { void press(int x) {} };
})"),
      parse_cpp("canvas.cpp", R"(#include "canvas.hpp"
void ui::Canvas::press(int x) {}
void show(ui::Canvas &open, ui::Fixed &fixed, int x) {
  open.press(x);
  fixed.press(x);
})"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 2U);
  EXPECT_EQ(result[0].target, nullptr);
  EXPECT_EQ(result[0].status, "unsupported");
  ASSERT_EQ(files[1].functions.size(), 2U);
  EXPECT_EQ(result[1].target, &files[1].functions[1].parameters[0]);
}

TEST(NativeCppLinks, KeepsVirtualOverloadedAndShadowedCallsUnresolved) {
  const std::vector files{
      parse_cpp("paint.hpp", R"(struct Painter {
  virtual void paint(int color);
  void shade(int color);
  void shade(float color);
  void test(int color) {
    void (*paint)(int) = nullptr;
    paint(color);
  }
};
struct Derived : Painter {
  void paint(int color);
};)"),
      parse_cpp("paint.cpp", R"(#include "paint.hpp"
void Painter::paint(int color) {}
void Painter::shade(int color) {}
void Derived::paint(int color) {}
void run(Painter &brush, Derived &derived, int color) {
  brush.paint(color);
  brush.shade(color);
  derived.paint(color);
  auto unknown = brush;
  unknown.paint(color);
})"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 5U);
  for (const auto &link : result) {
    EXPECT_EQ(link.target, nullptr);
  }
}

TEST(NativeCppLinks, UsesNearestOwnerAndKeepsAnonymousNamespaceMethodsFileLocal) {
  const std::vector files{
      parse_cpp("first.cpp", R"(namespace {
struct Private { void paint(int first) {} };
void first(Private &brush, int color) { brush.paint(color); }
}
struct Painter { void paint(int outer) {} };
namespace ui {
struct Painter { void paint(int inner); };
void render(Painter &inner, ::Painter &outer, int color) {
  inner.paint(color);
  outer.paint(color);
}
})"),
      parse_cpp("second.cpp", R"(namespace {
struct Private { void paint(int second) {} };
void second(Private &brush, int color) { brush.paint(color); }
})"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 4U);
  ASSERT_NE(result[0].target, nullptr);
  EXPECT_EQ(result[0].target->name, "first");
  EXPECT_EQ(result[1].target, nullptr);
  ASSERT_NE(result[2].target, nullptr);
  EXPECT_EQ(result[2].target->name, "outer");
  ASSERT_NE(result[3].target, nullptr);
  EXPECT_EQ(result[3].target->name, "second");
}

TEST(NativeCppLinks, MemberDeclarationsHideFreeFunctionsEvenWithoutADefinition) {
  const std::vector files{parse_cpp("paint.cpp", R"(void paint(int global) {}
struct Painter {
  static void paint(int local);
  struct Preview {
    void preview(int color) { paint(color); }
  };
  void repaint(int color) { paint(color); }
};
void render(int color) { paint(color); }
)")};
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 3U);
  EXPECT_EQ(result[0].target, nullptr);
  EXPECT_EQ(result[1].target, nullptr);
  EXPECT_EQ(result[2].target, &files[0].functions[0].parameters[0]);
}

TEST(NativeCppLinks, PreservesDirectCallsFromDerivedClasses) {
  const std::vector files{parse_cpp("paint.cpp", R"(void finish(int global) {}
struct Base { virtual void preview(int color) {} };
struct Painter : Base {
  void paint(int local);
  void repaint(int color) {
    paint(color);
    finish(color);
  }
};
void Painter::paint(int local) {}
)")};
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 2U);
  ASSERT_EQ(files[0].functions.size(), 4U);
  EXPECT_EQ(result[0].target, &files[0].functions[3].parameters[0]);
  EXPECT_EQ(result[1].target, &files[0].functions[0].parameters[0]);
}
} // namespace
