#include "flow.hpp"
#include "parser.hpp"

#include <gtest/gtest.h>

namespace {
sq::SourceFile parse(std::string_view path, std::string_view text) {
  auto file = sq::parse_file(std::string(path), text, sq::language_for(path));
  EXPECT_FALSE(file.has_errors) << path;
  return file;
}

TEST(NativeFlow, NestedKeywordCallUsesTheEarlierAlias) {
  const auto file = parse("app.py", R"(def render(title, subtitle):
    label = title
    display(first=label, detail=format_text(text=label), change=(label := subtitle), final=label)
)");
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions.front();
  ASSERT_EQ(function.calls.size(), 2U);
  const auto &outer = function.calls[0];
  const auto &inner = function.calls[1];
  ASSERT_EQ(outer.arguments.size(), 4U);
  ASSERT_EQ(inner.arguments.size(), 1U);

  const auto result = sq::flows(function);
  ASSERT_EQ(result.size(), 4U);
  EXPECT_EQ(result[0].parameter, &function.parameters[0]);
  EXPECT_EQ(result[0].argument, &outer.arguments[0]);
  EXPECT_EQ(result[1].parameter, &function.parameters[0]);
  EXPECT_EQ(result[1].argument, &inner.arguments[0]);
  EXPECT_EQ(result[1].via, (sq::Names{"label"}));
  EXPECT_EQ(result[2].parameter, &function.parameters[1]);
  EXPECT_EQ(result[2].argument, &outer.arguments[2]);
  EXPECT_EQ(result[3].parameter, &function.parameters[1]);
  EXPECT_EQ(result[3].argument, &outer.arguments[3]);
}

TEST(NativeFlow, BlockRebindingPreservesTheOuterAlias) {
  const auto file = parse("app.js", R"(function render(title, subtitle) {
    let label = title;
    {
        let label = 'draft';
        display(label);
        label = subtitle;
        label = formatText(label);
        display(label);
    }
    display(label);
})");
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions.front();
  ASSERT_EQ(function.calls.size(), 4U);
  const auto result = sq::flows(function);
  ASSERT_EQ(result.size(), 2U);
  EXPECT_EQ(result[0].parameter->name, "subtitle");
  EXPECT_EQ(result[0].argument, &function.calls[1].arguments[0]);
  EXPECT_EQ(result[1].parameter->name, "title");
  EXPECT_EQ(result[1].argument, &function.calls[3].arguments[0]);
}

TEST(NativeFlow, ParallelSwapReadsBothOriginalParameters) {
  const auto file = parse("app.go", R"(package greeting
func render(first, second string) {
    first, second = second, first
    display(first, second)
})");
  ASSERT_EQ(file.functions.size(), 1U);
  const auto result = sq::flows(file.functions.front());
  ASSERT_EQ(result.size(), 2U);
  EXPECT_EQ(result[0].parameter->name, "second");
  EXPECT_EQ(result[0].via, (sq::Names{"first"}));
  EXPECT_EQ(result[1].parameter->name, "first");
  EXPECT_EQ(result[1].via, (sq::Names{"second"}));
}

TEST(NativeLinks, PythonDoesNotGuessDispatchAcrossKnownImportedSubclasses) {
  for (const auto *source : {"from .base import Card as Base\nclass Child(Base): pass\n",
                             "from . import base\nclass Child(base.Card): pass\n",
                             "import pkg.base as base\nclass Child(base.Card): pass\n"}) {
    const std::vector files{parse("pkg/base.py", R"(class Card:
    def render(self, title):
        self.caption(title)
    def caption(self, text):
        return text
)"), parse("pkg/child.py", source)};
    const auto links = sq::links(files);
    ASSERT_EQ(links.size(), 1U);
    EXPECT_EQ(links[0].target, nullptr) << source;
  }
}

TEST(NativeLinks, PythonMethodRespectsImplicitClassCellAndNonlocalRebinding) {
  const std::vector files{parse("card.py", R"(def __class__(value):
    return value
class Card:
    def render(self, title):
        def change():
            nonlocal self
            self = other
        change()
        self.caption(title)
        __class__(title)
    def caption(self, text):
        return text
)")};
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 2U);
  EXPECT_EQ(links[0].target, nullptr);
  EXPECT_EQ(links[1].target, nullptr);
}

TEST(NativeLinks, PythonSpellingCollisionsDoNotChooseTheFirstDefinition) {
  const std::vector files{parse("card.py", R"(class C:
    def __paint(self, first): pass
    def _C__paint(self, second): pass
    def render(self, title):
        self.__paint(title)
class Unicode:
    def K(self, first): pass
    def K(self, second): pass
    def render(self, title):
        self.K(title)
)")};
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 2U);
  EXPECT_EQ(links[0].target, nullptr);
  EXPECT_EQ(links[1].target, nullptr);
}

TEST(NativeLinks, PythonBoundReceiverCannotBeSuppliedAgainByKeyword) {
  const std::vector files{parse("card.py", R"(class Card:
    def render(instance, title):
        instance.caption(title, suffix=title)
        instance.caption(instance=title)
    def caption(instance, text, *, suffix):
        return text
)")};
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 3U);
  ASSERT_NE(links[0].target, nullptr);
  ASSERT_NE(links[1].target, nullptr);
  EXPECT_EQ(links[0].target->name, "text");
  EXPECT_EQ(links[1].target->name, "suffix");
  EXPECT_EQ(links[2].target, nullptr);
  EXPECT_EQ(links[2].status, "unmapped");
}

TEST(NativeLinks, PythonBindsKeywordsThroughRelativeImportAliases) {
  const std::vector files{
      parse("gallery/app.py", R"(from . import helpers
from .helpers import decorate as chosen
def render(title, tags):
    chosen(note='preview', label=title)
    helpers.decorate(label=title)
    chosen(*tags)
)"),
      parse("gallery/helpers.py", "def decorate(label, *, note=''):\n    return label\n"),
  };
  ASSERT_EQ(files[1].functions.size(), 1U);
  ASSERT_EQ(files[1].functions[0].parameters.size(), 2U);
  const auto &target = files[1].functions[0];
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 4U);
  EXPECT_EQ(result[0].target, &target.parameters[1]);
  EXPECT_EQ(result[1].target, &target.parameters[0]);
  EXPECT_EQ(result[2].target, &target.parameters[0]);
  EXPECT_EQ(result[3].target, nullptr);
  EXPECT_EQ(result[3].status, "unmapped");
}

TEST(NativeLinks, EcmascriptResolvesOnlyNamedExports) {
  for (const std::string extension : {".js", ".ts", ".tsx"}) {
    SCOPED_TRACE(extension);
    const std::vector files{
        parse("app" + extension, R"(import {decorate as chosen, preview} from './helpers';
function render(title) { chosen(title); preview(title); })"),
        parse("helpers" + extension, R"(export function decorate(label) { return label; }
function preview(label) { return label; })"),
    };
    ASSERT_EQ(files[1].functions.size(), 2U);
    const auto result = sq::links(files);
    ASSERT_EQ(result.size(), 2U);
    EXPECT_EQ(result[0].target, &files[1].functions[0].parameters[0]);
    EXPECT_EQ(result[0].status, "resolved");
    EXPECT_EQ(result[1].target, nullptr);
    EXPECT_EQ(result[1].status, "unresolved");
  }
}

TEST(NativeLinks, GoLinksSamePackageAndOnlyExportedImportedFunctions) {
  const std::vector files{
      parse("app.go", R"(package gallery
import labels "./labels"
func render(title string) { decorate(title); labels.Decorate(title); labels.preview(title) }
)"),
      parse("helpers.go", "package gallery\nfunc decorate(label string) {}\n"),
      parse("labels/display.go",
            "package labels\nfunc Decorate(label string) {}\nfunc preview(label string) {}\n"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 3U);
  EXPECT_EQ(result[0].target, &files[1].functions[0].parameters[0]);
  EXPECT_EQ(result[1].target, &files[2].functions[0].parameters[0]);
  EXPECT_EQ(result[2].target, nullptr);
  EXPECT_EQ(result[2].status, "unresolved");
}

TEST(NativeLinks, RustResolvesNestedModulesAndImportAliases) {
  const std::vector files{
      parse("lib.rs", R"(mod gallery;
use crate::gallery::labels::decorate as chosen;
fn render(title: &str) { chosen(title); gallery::labels::decorate(title); }
)"),
      parse("gallery/mod.rs", "pub mod labels;\n"),
      parse("gallery/labels.rs", "pub fn decorate(label: &str) {}\n"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 2U);
  EXPECT_EQ(result[0].target, &files[2].functions[0].parameters[0]);
  EXPECT_EQ(result[1].target, &files[2].functions[0].parameters[0]);
}

TEST(NativeLinks, RustSeparatesBinaryAndLibraryRootsInTheSameDirectory) {
  const std::vector files{
      parse("src/main.rs",
            R"(fn render(title: i32) { crate::display(title); crate::preview(title); }
fn preview(label: i32) {}
)"),
      parse("src/lib.rs", "pub fn display(label: i32) { show(label); }\n"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 3U);
  EXPECT_EQ(result[0].target, nullptr);
  EXPECT_EQ(result[0].status, "unresolved");
  EXPECT_EQ(result[1].target, &files[0].functions[1].parameters[0]);
  EXPECT_EQ(result[1].status, "resolved");
}

TEST(NativeLinks, RustKeepsLocalLinksInModulesWithAmbiguousCrateOwnership) {
  const std::vector files{
      parse("src/main.rs", "mod labels;\nfn render(title: i32) { labels::decorate(title); }\n"),
      parse("src/lib.rs", "mod labels;\npub fn present(title: i32) { labels::decorate(title); }\n"),
      parse("src/labels.rs",
            R"(pub fn decorate(label: i32) { self::preview(label); crate::render(label); }
fn preview(label: i32) {}
)"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 4U);
  for (const auto index : {0, 1, 3}) {
    EXPECT_EQ(result[index].target, nullptr);
    EXPECT_EQ(result[index].status, "unresolved");
  }
  EXPECT_EQ(result[2].target, &files[2].functions[1].parameters[0]);
  EXPECT_EQ(result[2].status, "resolved");
}

TEST(NativeLinks, CFileLocalDefinitionIsPrivateToItsFile) {
  const std::vector files{
      parse("app.c", "void render(const char *title) { decorate(title); preview(title); }\n"),
      parse("helpers.c", "static void decorate(const char *label) {}\n"
                         "void preview(const char *label) {}\n"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 2U);
  EXPECT_EQ(result[0].target, nullptr);
  EXPECT_EQ(result[0].status, "unresolved");
  ASSERT_EQ(files[1].functions.size(), 2U);
  ASSERT_EQ(files[1].functions[1].parameters.size(), 1U);
  EXPECT_EQ(result[1].target, &files[1].functions[1].parameters[0]);
  EXPECT_EQ(result[1].status, "resolved");
}

TEST(NativeLinks, CppStopsAtOverloadEvenWithASameFileCandidate) {
  const std::vector files{
      parse("app.cpp", R"(namespace visual {
void decorate(const char *label) {}
void render(const char *title) { decorate(title); }
})"),
      parse("helpers.cpp", "namespace visual { void decorate(int count) {} }\n"),
  };
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 1U);
  EXPECT_EQ(result[0].target, nullptr);
  EXPECT_EQ(result[0].status, "ambiguous");
}
} // namespace
