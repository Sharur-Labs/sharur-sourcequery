#include "parser.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {

auto shadowed_calls(const sq::Function &function, const std::string &name) -> sq::Names {
  sq::Names result;
  for (const auto &call : function.calls) {
    const auto shadowed = std::any_of(
        call.arguments.begin(), call.arguments.end(), [&](const sq::Argument &argument) {
          return std::any_of(function.assignments.begin(), function.assignments.end(),
                             [&](const sq::Assignment &assignment) {
                               return assignment.name == name && assignment.identifiers.empty() &&
                                      assignment.offset <= argument.offset &&
                                      argument.offset < assignment.scope_end &&
                                      std::find(argument.identifiers.begin(),
                                                argument.identifiers.end(),
                                                name) != argument.identifiers.end();
                             });
        });
    if (shadowed) {
      result.push_back(call.callee);
    }
  }
  return result;
}

TEST(CompiledNative, HandlesCDeclaratorsAndCallIdentifiers) {
  const auto file = sq::parse_file("arrange.c", R"(
        void empty(void) {}
        int (*choose(int title))(int unused) { return 0; }
        static void arrange(int title, int, int *other, void (*visit)(int)) {
            int copy = title, *reference = other;
            copy += title;
            report(copy, *reference, (*visit)(title));
        }
    )",
                                   "c");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 3U);
  EXPECT_TRUE(file.functions[0].parameters.empty());
  ASSERT_EQ(file.functions[1].parameters.size(), 1U);
  EXPECT_EQ(file.functions[1].parameters[0].name, "title");
  const auto &arrange = file.functions[2];
  EXPECT_TRUE(arrange.file_local);
  ASSERT_EQ(arrange.parameters.size(), 3U);
  EXPECT_EQ(arrange.parameters[1].position, 3);
  EXPECT_EQ(arrange.parameters[2].name, "visit");
  ASSERT_EQ(arrange.assignments.size(), 3U);
  EXPECT_EQ(arrange.assignments[1].identifiers, (sq::Names{"other"}));
  EXPECT_EQ(arrange.assignments[2].identifiers, (sq::Names{"copy", "title"}));
  ASSERT_EQ(arrange.calls.size(), 2U);
  const auto &report = arrange.calls[0];
  EXPECT_TRUE(report.supported);
  ASSERT_EQ(report.arguments.size(), 3U);
  EXPECT_EQ(report.arguments[1].identifiers, (sq::Names{"reference"}));
  EXPECT_TRUE(report.arguments[2].identifiers.empty());
  EXPECT_EQ(arrange.calls[1].callee, "(*visit)");
  EXPECT_FALSE(arrange.calls[1].supported);
}

TEST(CompiledNative, PreservesFileScopeBindingsInC) {
  const auto file = sq::parse_file("gallery.c", R"(
        static void paint(int shade);
        void paint(int shade) {}
        static void (*preview)(int);
        void entry(int shade) { paint(shade); preview(shade); }
    )",
                                   "c");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 2U);
  EXPECT_TRUE(file.functions[0].file_local);
  const auto &entry = file.functions[1];
  ASSERT_EQ(entry.calls.size(), 2U);
  EXPECT_TRUE(entry.calls[0].supported);
  EXPECT_FALSE(entry.calls[1].supported);
}

TEST(CompiledNative, ReadsCppScopeAndExcludesNestedLambdaCalls) {
  const auto file = sq::parse_file("layout.cpp", R"(
        namespace studio::detail {
            namespace { void private_paint(int x) {} }
            void paint(int x) {}
            struct Gallery {
                void show(int x) {
                    auto nested = [x](int y) { hidden(x, y); };
                    if (int copy = x) studio::detail::paint(copy);
                    this->finish(x);
                }
            };
        }
    )",
                                   "cpp");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 3U);
  EXPECT_TRUE(file.functions[0].file_local);
  EXPECT_EQ(file.functions[1].scope, "studio::detail");
  const auto &show = file.functions[2];
  EXPECT_EQ(show.scope, "studio::detail::Gallery");
  EXPECT_FALSE(show.eligible);
  EXPECT_TRUE(show.member);
  ASSERT_EQ(show.calls.size(), 2U);
  EXPECT_EQ(show.calls[0].callee, "studio::detail::paint");
  EXPECT_TRUE(show.calls[0].supported);
  EXPECT_FALSE(show.calls[1].supported);
  ASSERT_NE(show.calls[1].receiver, 0U);
  EXPECT_EQ(file.receiver_types.at(show.calls[1].receiver - 1), "this");
  const auto copy = std::find_if(show.assignments.begin(), show.assignments.end(),
                                 [](const sq::Assignment &item) { return item.name == "copy"; });
  ASSERT_NE(copy, show.assignments.end());
  EXPECT_EQ(copy->identifiers, (sq::Names{"x"}));
  EXPECT_LT(show.calls[0].arguments[0].offset, copy->scope_end);
  EXPECT_GT(show.calls[1].arguments[0].offset, copy->scope_end);
}

TEST(CompiledNative, ExtractsCppReceiversFromExplicitLexicalBindings) {
  const auto file = sq::parse_file("panel.cpp", R"(
        namespace scene {
        struct Widget {
            Widget(int);
            void show();
        };
        void Widget::show() {}
        void paint(Widget &reference, ::scene::Widget *pointer, int value) {
            Widget obj{value}, from_value(value);
            from_value.show();
            reference.show();
            pointer->show();
            obj.show();
            {
                auto obj = get();
                obj.show();
            }
            {
                using Widget = AnotherWidget;
                Widget obj{value};
                obj.show();
            }
            for (auto &obj : widgets) {
                obj.show();
            }
            {
                Widget *obj = pointer;
                obj->show();
            }
            obj.show();
            auto inferred = obj;
            inferred.show();
        }
        }
    )",
                                   "cpp");
  ASSERT_FALSE(file.has_errors);
  EXPECT_EQ(file.cpp_classes, (sq::Names{"scene::Widget"}));
  ASSERT_EQ(file.functions.size(), 2U);
  EXPECT_TRUE(file.functions[0].member);
  const auto &paint = file.functions[1];
  ASSERT_EQ(paint.calls.size(), 11U);
  sq::Names owners;
  for (const auto &call : paint.calls) {
    const auto id = call.receiver;
    owners.push_back(id == 0 ? "" : file.receiver_types.at(id - 1));
    if (id != 0) {
      ASSERT_NE(call.cpp_name, 0U);
      EXPECT_EQ(file.cpp_call_names.at(call.cpp_name - 1), "show");
    }
  }
  EXPECT_EQ(owners, (sq::Names{"Widget", "Widget", "::scene::Widget", "Widget", "", "", "",
                              "", "Widget", "Widget", ""}));
}

TEST(CompiledNative, RecordsCppDispatchBlockersAndAnonymousOwners) {
  const auto file = sq::parse_file("panel.hpp", R"(
        namespace scene {
        class Widget {
            virtual void update();
            void show();
            void show(int);
            static void hide() {}
        };
        struct Panel : Widget {
            void update();
            void hide() {}
        };
        namespace {
        struct Temporary {};
        }
        }
    )",
                                   "cpp");
  ASSERT_FALSE(file.has_errors);
  EXPECT_EQ(file.cpp_classes, (sq::Names{"scene::Widget", "scene::Panel"}));
  EXPECT_EQ(file.cpp_local_classes, (sq::Names{"scene::Temporary"}));
  EXPECT_EQ(file.cpp_blocked_members,
            (sq::Names{"scene::Widget::update", "scene::Widget::show"}));
  ASSERT_EQ(file.cpp_bases.size(), 1U);
  EXPECT_EQ(file.cpp_bases.front().owner, "scene::Panel");
  EXPECT_EQ(file.cpp_bases.front().base, "Widget");
  EXPECT_EQ(file.cpp_static_members, (sq::Names{"scene::Widget::hide"}));
  ASSERT_EQ(file.functions.size(), 2U);
  EXPECT_TRUE(file.functions[0].member);
  EXPECT_TRUE(file.functions[0].static_member);
  EXPECT_FALSE(file.functions[0].file_local);
}

TEST(CompiledNative, BlocksAliasShadowsInRelativeCppQualifiers) {
  const auto file = sq::parse_file("panel.cpp", R"(
        namespace scene {
        using ::ui::Widget;
        void draw(int value) {
            Widget::show(value);
            ::Widget::show(value);
            {
                using Panel = AnotherPanel;
                Panel::show(value);
            }
            Panel::show(value);
        }
        }
    )",
                                   "cpp");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &calls = file.functions[0].calls;
  ASSERT_EQ(calls.size(), 4U);
  EXPECT_FALSE(calls[0].supported);
  EXPECT_TRUE(calls[1].supported);
  EXPECT_FALSE(calls[2].supported);
  EXPECT_TRUE(calls[3].supported);
}

TEST(CompiledNative, TracksRustPatternsAndUseAliases) {
  const auto file = sq::parse_file("src/main.rs", R"(
        use crate::layout::{paint as decorate};
        mod gallery {
            fn show(x: i32, _: i32, mut shade: i32) {
                for (x, _) in pairs(x) { during(x); }
                if let Some(x) = selected(x) { inside(x); } else { alternate(x); }
                while let Some(x) = next(x) { repeated(x); }
                crate::layout::paint::<i32>(x);
            }
        }
    )",
                                   "rust");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.imports.size(), 1U);
  EXPECT_EQ(file.imports[0].local, "decorate");
  EXPECT_EQ(file.imports[0].module, "crate::layout");
  EXPECT_EQ(file.imports[0].member, "paint");
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &show = file.functions[0];
  EXPECT_EQ(show.scope, "gallery");
  ASSERT_EQ(show.parameters.size(), 2U);
  EXPECT_EQ(show.parameters[1].position, 3);
  ASSERT_EQ(show.assignments.size(), 3U);
  EXPECT_EQ(shadowed_calls(show, "x"), (sq::Names{"during", "inside", "repeated"}));
  ASSERT_FALSE(show.calls.empty());
  EXPECT_TRUE(show.calls.back().supported);
}

TEST(CompiledNative, LimitsRustMatchBindingsToTheirArmAndGuard) {
  const auto file = sq::parse_file("src/main.rs", R"(
        fn run(x: i32, shade: i32) {
            match choose(x) {
                Preview::Label(x) | Preview::Theme { title: x } if guard(x, shade) => show(x),
                Preview::Label(x) => label(x),
                _ => fallback(x),
            };
            after(x);
        }
    )",
                                   "rust");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &run = file.functions[0];
  ASSERT_EQ(run.calls.size(), 6U);
  ASSERT_EQ(run.assignments.size(), 2U);
  EXPECT_EQ(shadowed_calls(run, "x"), (sq::Names{"guard", "show", "label"}));
  EXPECT_TRUE(shadowed_calls(run, "shade").empty());
}

TEST(CompiledNative, TracksGoPackageSelectorsAndArgumentSlots) {
  const auto file = sq::parse_file("gallery/show.go", R"(
        package gallery
        import canvas "./styles"
        func (g Gallery) show(first, second string, _ int, names ...string) {
            a, b := first, second
            a, b = b, a
            canvas.Paint(a, b, names...)
            g.Paint(a)
            {
                canvas := g
                canvas.Paint(a)
            }
            canvas.Paint(b)
        }
    )",
                                   "go");
  ASSERT_FALSE(file.has_errors);
  EXPECT_EQ(file.package, "gallery");
  ASSERT_EQ(file.imports.size(), 1U);
  EXPECT_EQ(file.imports[0].module, "./styles");
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &show = file.functions[0];
  EXPECT_FALSE(show.eligible);
  ASSERT_EQ(show.parameters.size(), 3U);
  EXPECT_EQ(show.parameters[1].position, 2);
  EXPECT_EQ(show.parameters[2].position, 4);
  EXPECT_EQ(show.parameters[2].kind, sq::BindingKind::variadic_positional);
  ASSERT_EQ(show.assignments.size(), 5U);
  EXPECT_EQ(show.assignments[2].offset, show.assignments[3].offset);
  ASSERT_EQ(show.calls.size(), 4U);
  EXPECT_TRUE(show.calls[0].supported);
  EXPECT_FALSE(show.calls[1].supported);
  EXPECT_FALSE(show.calls[2].supported);
  EXPECT_TRUE(show.calls[3].supported);
  ASSERT_EQ(show.calls[0].arguments.size(), 3U);
  EXPECT_EQ(show.calls[0].arguments[2].kind, sq::BindingKind::variadic_positional);
  EXPECT_EQ(show.calls[0].arguments[2].identifiers, (sq::Names{"names"}));
}

} // namespace
