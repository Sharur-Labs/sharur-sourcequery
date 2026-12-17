#include "flow.hpp"
#include "parser.hpp"

#include <gtest/gtest.h>

namespace {
sq::SourceFile parse(std::string path, std::string_view text) {
  auto file = sq::parse_file(std::move(path), text, "cpp");
  EXPECT_FALSE(file.has_errors) << file.path;
  return file;
}

TEST(NativeCppFieldReceivers, FollowsFieldsFromTheirDeclaringScope) {
  const std::vector files{
      parse("widget.hpp", R"(namespace widgets {
struct Widget { void draw(int expected); };
struct Pair { Widget &widget; };
struct Panel {
  Widget value;
  Widget *pointer;
  Pair pair;
  void draw_all(int color);
};
})"),
      parse("widget.cpp", R"(#include "widget.hpp"
void widgets::Widget::draw(int expected) {}
struct Widget { void draw(int other) {} };
void widgets::Panel::draw_all(int color) {
  value . draw(color);
  this->value.draw(color);
  pointer->draw(color);
  this->pair.widget.draw(color);
}
void repaint(widgets::Panel &panel, widgets::Panel *pointer, int color) {
  panel.value.draw(color);
  pointer->pair.widget.draw(color);
})"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 6U);
  for (const auto &link : result) {
    ASSERT_NE(link.target, nullptr) << link.status;
    EXPECT_EQ(link.target->name, "expected");
  }
  ASSERT_EQ(files[1].functions[2].calls.size(), 4U);
  EXPECT_EQ(files[1].functions[2].calls[0].callee, "value . draw");
  EXPECT_EQ(files[1].functions[2].calls[3].callee, "this->pair.widget.draw");
}

TEST(NativeCppFieldReceivers, DoesNotBypassShadowingOrDispatchChecks) {
  const std::vector files{
      parse("widget.cpp", R"(struct Widget { void draw(int expected) {} };
struct Virtual { virtual void draw(int color) {} };
struct Overloaded { void draw(int color) {} void draw(float color) {} };
struct Smart { Widget *operator->(); };
namespace other { extern Widget value; }
struct Panel {
  Widget value;
  Virtual &virtual_widget;
  Overloaded overloaded;
  Smart smart;
  Widget **indirect;
  void draw_all(int color) {
    {
      auto value = this->value;
      value.draw(color);
      this->value.draw(color);
    }
    {
      using other::value;
      value.draw(color);
    }
    virtual_widget.draw(color);
    overloaded.draw(color);
    smart->draw(color);
    indirect->draw(color);
  }
};)"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 7U);
  ASSERT_NE(result[1].target, nullptr);
  EXPECT_EQ(result[1].target->name, "expected");
  for (const auto index : {0U, 2U, 3U, 4U, 5U, 6U}) {
    EXPECT_EQ(result[index].target, nullptr) << index;
  }
}

TEST(NativeCppFieldReceivers, LeavesHiddenTypesAndUnprovenBasesUnresolved) {
  const std::vector files{
      parse("widget.cpp", R"(struct Widget { void draw(int global) {} };
struct Base {};
namespace external { struct Widget { void draw(int imported) {} }; }
namespace inherited {
struct Base { struct Widget { void draw(int inherited) {} }; };
struct Panel : Base {
  Widget item;
  void draw(int color) { item.draw(color); }
};
}
namespace declarations {
using ::external::Widget;
struct Panel {
  struct Widget { void draw(int nested) {} };
  Widget item;
  void draw(int color) { item.draw(color); }
};
}
namespace directives {
namespace exported {
struct Widget { void draw(int imported) {} };
struct Base { virtual void paint(int color) {} };
}
using namespace exported;
struct Derived : Base { void paint(int color) {} };
struct Panel {
  Widget item;
  ::directives::Derived *derived;
  void draw(int color) { item.draw(color); derived->paint(color); }
};
}
void paint(directives::Panel &panel, int color) { panel.derived->paint(color); }
namespace overloads {
struct Parent { void draw(const char *color) {} };
struct Derived : Parent {
  using Parent::draw;
  void draw(int color) {}
};
struct Panel {
  ::overloads::Derived item;
  void draw() { item.draw("blue"); }
};
})"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 6U);
  for (const auto &link : result) {
    EXPECT_EQ(link.target, nullptr);
  }
}

TEST(NativeCppFieldReceivers, KeepsAlternativeClassDefinitionsUnresolved) {
  const std::vector files{
      parse("widget.cpp", R"(struct Widget { void draw(int value) {} };
struct Smart { Widget *operator->(); };
#if FLAG
struct Panel { Widget *widget; };
#else
struct Panel { Smart widget; };
#endif
void repaint(Panel &panel, int value) { panel.widget->draw(value); })"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 1U);
  EXPECT_EQ(result[0].target, nullptr);
}
} // namespace
