#include "parser.hpp"
#include "flow.hpp"

#include <gtest/gtest.h>

#include <string>

TEST(ScriptNative, PythonRetainsArgumentKindsAndByteLocations) {
  const std::string source = u8"def show(café, /, label, *parts, accent=None, **settings):\n"
                             "    caption = café\n"
                             "    draw('é', caption, color=accent, *parts, **settings)\n";
  const auto file = sq::parse_file("labels.py", source, "python");
  EXPECT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions.front();
  ASSERT_EQ(function.parameters.size(), 5U);
  EXPECT_EQ(function.parameters[0].name, u8"café");
  EXPECT_EQ(function.parameters[0].kind, sq::BindingKind::positional_only);
  EXPECT_EQ(function.parameters[2].kind, sq::BindingKind::variadic_positional);
  EXPECT_EQ(function.parameters[3].kind, sq::BindingKind::keyword_only);
  EXPECT_EQ(function.parameters[4].kind, sq::BindingKind::variadic_keyword);
  ASSERT_EQ(function.calls.size(), 1U);
  const auto &arguments = function.calls.front().arguments;
  ASSERT_EQ(arguments.size(), 5U);
  EXPECT_EQ(arguments[1].offset, source.rfind("caption"));
  EXPECT_EQ(arguments[1].column, 16);
  EXPECT_EQ(sq::argument_keyword(arguments[2]), "color");
  EXPECT_EQ(arguments[2].identifiers, (sq::Names{"accent"}));
  EXPECT_EQ(arguments[3].kind, sq::BindingKind::variadic_positional);
  EXPECT_EQ(arguments[4].kind, sq::BindingKind::variadic_keyword);
  ASSERT_EQ(function.assignments.size(), 1U);
  EXPECT_EQ(function.assignments[0].identifiers, (sq::Names{u8"café"}));
}

TEST(ScriptNative, PythonUsesComprehensionScopeAndKeepsNestedCallsSeparate) {
  const auto file = sq::parse_file("labels.py", R"(
def outer(label):
    def nested(item):
        paint(item)
    [draw(label) for label in labels(label)]
    draw(label)
    for label in labels:
        paint(label)
)",
                                   "python");
  EXPECT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 2U);
  const auto &outer = file.functions[0];
  const auto &nested = file.functions[1];
  EXPECT_TRUE(outer.eligible);
  EXPECT_FALSE(nested.eligible);
  ASSERT_EQ(outer.calls.size(), 4U);
  EXPECT_TRUE(outer.calls[0].arguments[0].identifiers.empty());
  EXPECT_EQ(outer.calls[1].arguments[0].identifiers, (sq::Names{"label"}));
  EXPECT_EQ(outer.calls[2].arguments[0].identifiers, (sq::Names{"label"}));
  ASSERT_EQ(outer.assignments.size(), 2U);
  EXPECT_EQ(outer.assignments[0].name, "nested");
  EXPECT_EQ(outer.assignments[1].name, "label");
  EXPECT_EQ(outer.assignments[1].scope_end, 0U);
  ASSERT_EQ(nested.calls.size(), 1U);
  EXPECT_FALSE(nested.calls[0].supported);
}

TEST(ScriptNative, PythonWithBindsTargetsAfterEachContextExpression) {
  const std::string source = R"(
async def show(label):
    async with reader(label) as label, reader(label) as other:
        draw(label, other)
    draw(label)
)";
  const auto file = sq::parse_file("labels.py", source, "python");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions.front();
  ASSERT_EQ(function.assignments.size(), 2U);
  const auto &label = function.assignments[0];
  const auto &other = function.assignments[1];
  EXPECT_EQ(label.name, "label");
  EXPECT_EQ(other.name, "other");
  EXPECT_TRUE(label.identifiers.empty());
  EXPECT_TRUE(other.identifiers.empty());
  EXPECT_EQ(label.scope_end, 0U);
  EXPECT_EQ(other.scope_end, 0U);
  ASSERT_EQ(function.calls.size(), 4U);
  EXPECT_EQ(function.calls[0].arguments[0].identifiers, (sq::Names{"label"}));
  EXPECT_LT(function.calls[0].arguments[0].offset, label.offset);
  EXPECT_LT(label.offset, function.calls[1].arguments[0].offset);
  EXPECT_LT(function.calls[1].arguments[0].offset, other.offset);
  EXPECT_LT(other.offset, function.calls[2].arguments[0].offset);
}

TEST(ScriptNative, PythonNestedDefinitionRebindsItsNameAfterDeclaration) {
  const auto file = sq::parse_file("labels.py", R"(
def show(label):
    draw(label)
    def label(item):
        paint(item)
    draw(label)
)",
                                   "python");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 2U);
  const auto &outer = file.functions[0];
  const auto &inner = file.functions[1];
  ASSERT_EQ(outer.assignments.size(), 1U);
  const auto &binding = outer.assignments.front();
  EXPECT_EQ(binding.name, "label");
  EXPECT_TRUE(binding.identifiers.empty());
  EXPECT_EQ(binding.scope_end, 0U);
  ASSERT_EQ(outer.calls.size(), 2U);
  EXPECT_LT(outer.calls[0].arguments[0].offset, binding.offset);
  EXPECT_LT(binding.offset, outer.calls[1].arguments[0].offset);
  ASSERT_EQ(inner.calls.size(), 1U);
  EXPECT_EQ(inner.calls[0].callee, "paint");
}

TEST(ScriptNative, PythonImportsAndShadowedCallTargets) {
  const auto file = sq::parse_file("labels/main.py", R"(
import tools.labels, fonts.colors as colors
from . import render
from ..palettes import accent as highlight
def show(caption, render):
    colors.draw(caption)
    render.draw(caption)
    tools.labels.draw(caption)
    highlight(caption)
    paint = temporary
    paint(caption)
)",
                                   "python");
  EXPECT_FALSE(file.has_errors);
  ASSERT_EQ(file.imports.size(), 4U);
  EXPECT_EQ(file.imports[0].local, "tools");
  EXPECT_EQ(file.imports[0].module, "tools.labels");
  EXPECT_TRUE(file.imports[0].member.empty());
  EXPECT_EQ(file.imports[1].local, "colors");
  EXPECT_EQ(file.imports[2].module, ".");
  EXPECT_EQ(file.imports[2].member, "render");
  EXPECT_EQ(file.imports[3].local, "highlight");
  EXPECT_EQ(file.imports[3].module, "..palettes");
  EXPECT_EQ(file.imports[3].member, "accent");
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &calls = file.functions.front().calls;
  ASSERT_EQ(calls.size(), 5U);
  EXPECT_TRUE(calls[0].supported);
  EXPECT_FALSE(calls[1].supported);
  EXPECT_TRUE(calls[2].supported);
  EXPECT_TRUE(calls[3].supported);
  EXPECT_FALSE(calls[4].supported);
}

TEST(ScriptNative, JavaScriptExportsAndLexicalBindings) {
  const auto file = sq::parse_file("labels.js", R"(
import fallback, {decorate as caption} from './render.js';
import * as scene from './scene.js';
export default (label, ...parts) => caption(label, ...parts);
const draw = label => scene.render(label);
export {draw as preview};
export function show(label) {
    let value = label;
    for (const label of labels) { draw(label); }
    try { draw(value); } catch ({message: value}) { draw(value); }
    draw(value);
}
)",
                                   "javascript");
  EXPECT_FALSE(file.has_errors);
  ASSERT_EQ(file.imports.size(), 3U);
  EXPECT_EQ(file.imports[0].member, "default");
  EXPECT_EQ(file.imports[1].local, "caption");
  EXPECT_EQ(file.imports[1].member, "decorate");
  EXPECT_EQ(file.imports[2].local, "scene");
  EXPECT_TRUE(file.imports[2].member.empty());
  ASSERT_EQ(file.functions.size(), 3U);
  EXPECT_EQ(file.functions[0].exports, (sq::Names{"default"}));
  ASSERT_EQ(file.functions[0].parameters.size(), 2U);
  EXPECT_EQ(file.functions[0].parameters[1].kind, sq::BindingKind::variadic_positional);
  ASSERT_EQ(file.functions[0].calls.front().arguments.size(), 2U);
  EXPECT_EQ(file.functions[0].calls.front().arguments[1].kind, sq::BindingKind::variadic_positional);
  EXPECT_EQ(file.functions[1].exports, (sq::Names{"preview"}));
  EXPECT_EQ(file.functions[2].exports, (sq::Names{"show"}));
  const auto &assignments = file.functions[2].assignments;
  ASSERT_EQ(assignments.size(), 3U);
  EXPECT_EQ(assignments[0].identifiers, (sq::Names{"label"}));
  EXPECT_EQ(assignments[1].name, "label");
  EXPECT_EQ(assignments[2].name, "value");
  EXPECT_GT(assignments[0].scope_end, assignments[2].scope_end);
  EXPECT_GT(assignments[1].scope_end, assignments[1].offset);
  EXPECT_GT(assignments[2].scope_end, assignments[2].offset);
}

TEST(ScriptNative, TypeScriptSkipsTypeOnlyImportsAndSignatures) {
  const auto file = sq::parse_file("labels.ts", R"(
import type {Canvas} from './canvas';
import {type Color, paint} from './brush';
export function show(this: Canvas, label: string): string;
export function show(this: Canvas, label: string): string { return paint(label as string); }
)",
                                   "typescript");
  EXPECT_FALSE(file.has_errors);
  ASSERT_EQ(file.imports.size(), 1U);
  EXPECT_EQ(file.imports.front().local, "paint");
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions.front();
  ASSERT_EQ(function.parameters.size(), 1U);
  EXPECT_EQ(function.parameters.front().position, 1);
  ASSERT_EQ(function.calls.size(), 1U);
  EXPECT_EQ(function.calls[0].arguments[0].identifiers, (sq::Names{"label"}));
}

TEST(ScriptNative, TSXCollectsExpressionsAndSkipsDynamicCallLinks) {
  const auto file = sq::parse_file("labels.tsx", R"(
export const show = (label: string, title: string, Card: unknown) => {
    render(<Card title={title}>{label}</Card>);
    renderers[title](label);
    new Palette(label);
};
)",
                                   "tsx");
  EXPECT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 1U);
  const auto &function = file.functions.front();
  EXPECT_EQ(function.exports, (sq::Names{"show"}));
  ASSERT_EQ(function.calls.size(), 3U);
  EXPECT_EQ(function.calls[0].arguments[0].identifiers, (sq::Names{"title", "label"}));
  EXPECT_FALSE(function.calls[1].supported);
  EXPECT_FALSE(function.calls[2].supported);
}

TEST(ScriptNative, PythonMethodCallsBindTheInstanceAndKeepModuleHelpersVisible) {
  const auto file = sq::parse_file("labels.py", R"(
def helper(value):
    return value
class Render:
    def show(self, caption):
        self . paint(caption)
        helper(caption)
    def paint(self, value):
        return value
class Other:
    def paint(self, item):
        return item
)", "python");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 4U);
  const auto &show = file.functions[1];
  ASSERT_EQ(show.calls.size(), 2U);
  EXPECT_EQ(show.calls[0].callee, "self . paint");
  const std::vector<sq::SourceFile> files{file};
  std::vector<const sq::Function *> targets;
  std::vector<bool> bound;
  sq::visit_links(files, {}, [&](const sq::Call &, const sq::CallResolution &resolution) {
    targets.push_back(resolution.function);
    bound.push_back(resolution.bound_receiver);
  });
  EXPECT_EQ(targets, (std::vector<const sq::Function *>{&files[0].functions[2],
                                                      &files[0].functions[0]}));
  EXPECT_EQ(bound, (std::vector<bool>{true, false}));
  for (const auto &link : sq::links(files)) {
    ASSERT_NE(link.target, nullptr);
    EXPECT_EQ(link.target->name, "value");
  }
}

TEST(ScriptNative, PythonLeavesDecoratedShadowedAndReassignedMethodsUnresolved) {
  const auto file = sq::parse_file("labels.py", R"(
def helper(value):
    return value
class Render:
    def show(self, item, helper):
        helper(item)
        self.decorated(item)
        self.mutable(item)
        self.helper(item)
    @wrap
    def decorated(self, item):
        return item
    def mutable(self, item):
        return item
    def helper(self, item):
        return item
    helper = replacement
    def replace(self, replacement):
        self.mutable = replacement
    def rebound(self, item):
        self.unique(item)
        self = replacement
    def unique(self, item):
        return item
class Base:
    def show(self, item):
        self.unique(item)
    def unique(self, item):
        return item
class Derived(Base):
    def unique(self, item):
        return item
)", "python");
  ASSERT_FALSE(file.has_errors);
  std::vector<std::string> unresolved;
  sq::visit_links({file}, {}, [&](const sq::Call &call, const sq::CallResolution &resolution) {
    EXPECT_EQ(resolution.function, nullptr) << call.callee;
    unresolved.push_back(call.callee);
  });
  EXPECT_EQ(unresolved, (sq::Names{"helper", "self.decorated", "self.mutable", "self.helper",
                                   "self.unique", "self.unique"}));
}

TEST(ScriptNative, JavaScriptResolvesPrivateMethodsAndUnshadowedModuleHelpers) {
  const auto file = sq::parse_file("labels.js", R"(
function helper(value) { return value; }
export class Render {
  show(item) { this.#paint(item); helper(item); this.publicPaint(item); }
  #paint(value) { return value; }
  publicPaint(value) { return value; }
  shadow(item, helper) { helper(item); }
  static different(item) { this.#paint(item); }
  optional(item) { this.#paint?.(item); }
}
class Other {
  #paint(value) { return value; }
}
)", "javascript");
  ASSERT_FALSE(file.has_errors);
  const std::vector<sq::SourceFile> files{file};
  std::vector<const sq::Function *> targets;
  sq::visit_links(files, {}, [&](const sq::Call &, const sq::CallResolution &resolution) {
    targets.push_back(resolution.function);
    EXPECT_FALSE(resolution.bound_receiver);
  });
  EXPECT_EQ(targets, (std::vector<const sq::Function *>{&files[0].functions[2],
                                                      &files[0].functions[0], nullptr, nullptr,
                                                      nullptr, nullptr}));
}
