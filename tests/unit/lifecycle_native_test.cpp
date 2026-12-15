#include "lifecycle.hpp"
#include "parser.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {
sq::LifecycleAnchor formal(const sq::SourceFile &file, std::size_t function, std::size_t position) {
  const auto &parameter = file.functions.at(function).parameters.at(position);
  return {file.path, parameter.line, parameter.column, parameter.name};
}

sq::LifecycleAnchor argument(const sq::SourceFile &file, std::size_t function, std::size_t call,
                             std::string symbol) {
  const auto &argument = file.functions.at(function).calls.at(call).arguments.at(0);
  return {file.path, argument.line, argument.column, std::move(symbol)};
}

bool saw(const sq::LifecycleResult &result, std::string_view kind, std::string_view symbol) {
  return std::any_of(result.visits.begin(), result.visits.end(), [&](const auto &visit) {
    return visit.point.kind == kind && visit.point.symbol == symbol;
  });
}

TEST(NativeLifecycle, FindsAnchorsAcrossUnsortedAndRepeatedPaths) {
  const auto first = sq::parse_file("repeat.js", "function first(name) { sink(name); }",
                                    "javascript");
  const auto middle = sq::parse_file("other.js", "function first(name) { sink(name); }",
                                     "javascript");
  const auto last = sq::parse_file("repeat.js", "function later(item) { sink(item); }",
                                   "javascript");
  const sq::LifecycleIndex index({first, middle, last});
  auto repeated = formal(first, 0, 0);
  repeated.symbol.clear();
  EXPECT_THROW(static_cast<void>(index.walk(repeated, {})), std::invalid_argument);
  EXPECT_TRUE(index.walk(formal(first, 0, 0), argument(first, 0, 0, "name")).reached);
  EXPECT_TRUE(index.walk(formal(last, 0, 0), argument(last, 0, 0, "item")).reached);
  EXPECT_FALSE(index.walk(formal(first, 0, 0), argument(middle, 0, 0, "name")).reached);
}

TEST(NativeLifecycle, SiblingBranchesKeepTheirOwnValuesAndJoinAfterTheIf) {
  const auto source = sq::parse_file("label.js", R"(function flow(guest, alternate, compact) {
  let shown = guest;
  if (compact) {
    shown = alternate;
  } else {
    frame(shown);
  }
  frame(shown);
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto guest = formal(source, 0, 0);
  const auto alternate = formal(source, 0, 1);
  const auto otherwise = argument(source, 0, 0, "shown");
  const auto after = argument(source, 0, 1, "shown");

  const auto false_arm = index.walk(guest, otherwise);
  EXPECT_TRUE(false_arm.reached);
  EXPECT_TRUE(std::any_of(false_arm.visits.begin(), false_arm.visits.end(), [](const auto &visit) {
    return visit.status == "destination" && visit.point.branches.find("else") != std::string::npos;
  }));
  EXPECT_FALSE(index.walk(alternate, otherwise).reached);
  EXPECT_TRUE(index.walk(alternate, after).reached);
  const auto guest_after = index.walk(guest, after);
  EXPECT_TRUE(guest_after.reached);
  EXPECT_TRUE(saw(guest_after, "join", "shown"));
}

TEST(NativeLifecycle, BothArmsCanOverwriteTheEntryValue) {
  const auto source = sq::parse_file("label.js", R"(function flow(guest, compact) {
  let shown = guest;
  if (compact) {
    shown = "short";
  } else {
    shown = "long";
  }
  frame(shown);
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  EXPECT_FALSE(index.walk(formal(source, 0, 0), argument(source, 0, 0, "shown")).reached);
}

TEST(NativeLifecycle, ReturningArmDoesNotRebindTheContinuation) {
  const auto source = sq::parse_file("labels.js", R"(function flow(guest, alternate, compact) {
  let shown = guest;
  if (compact) {
    shown = alternate;
    return frame(shown);
  }
  frame(shown);
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto returning = argument(source, 0, 0, "shown");
  const auto after = argument(source, 0, 1, "shown");
  EXPECT_TRUE(index.walk(formal(source, 0, 1), returning).reached);
  EXPECT_FALSE(index.walk(formal(source, 0, 1), after).reached);
  EXPECT_TRUE(index.walk(formal(source, 0, 0), after).reached);
}

TEST(NativeLifecycle, OptionalLoopPreservesEntryAndDoLoopExecutesItsBody) {
  const auto source = sq::parse_file("labels.js", R"(function optional(guest, compact) {
  let shown = guest;
  while (compact) {
    shown = "compact";
    compact = false;
  }
  frame(shown);
}

function once(guest, compact) {
  let shown = guest;
  do {
    shown = "compact";
    compact = false;
  } while (compact);
  frame(shown);
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  EXPECT_TRUE(index.walk(formal(source, 0, 0), argument(source, 0, 0, "shown")).reached);
  EXPECT_FALSE(index.walk(formal(source, 1, 0), argument(source, 1, 0, "shown")).reached);
}

TEST(NativeLifecycle, ReturnsUseTheMatchedCallerEvenWhenSignaturesAreIdentical) {
  const auto source = sq::parse_file("labels.py", R"(def transform(text):
    return text

def page(person, spare):
    first = transform(person)
    second = transform(spare)
    display(first)
    display(second)
)",
                                     "python");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto person = formal(source, 1, 0);
  const auto first = argument(source, 1, 2, "first");
  const auto second = argument(source, 1, 3, "second");

  const auto matched = index.walk(person, first);
  EXPECT_TRUE(matched.reached);
  EXPECT_TRUE(saw(matched, "assignment", "first"));
  EXPECT_TRUE(saw(matched, "return", "text"));
  EXPECT_FALSE(index.walk(person, second).reached);
  const auto local_origin = index.walk(formal(source, 0, 0), {});
  EXPECT_TRUE(saw(local_origin, "assignment", "first"));
  EXPECT_TRUE(saw(local_origin, "assignment", "second"));
}

TEST(NativeLifecycle, FollowsResultsThroughADirectReturnAndOwnsItsIndexData) {
  const auto index = [] {
    const auto app = sq::parse_file("app.py", R"(from labels import relay

def page(person):
    label = relay(person)
    display(label)
)",
                                    "python");
    const auto labels = sq::parse_file("labels.py",
                                       "from formatters import transform\n\n"
                                       "def relay(text):\n    return transform(text)\n",
                                       "python");
    const auto formatters =
        sq::parse_file("formatters.py", "def transform(text):\n    return text\n", "python");
    EXPECT_FALSE(app.has_errors || labels.has_errors || formatters.has_errors);
    return sq::LifecycleIndex({app, labels, formatters});
  }();
  const auto result = index.walk({"app.py", 3, 10, "person"}, {"app.py", 5, 13, "label"});
  EXPECT_TRUE(result.reached);
  EXPECT_EQ(std::count_if(result.transitions.begin(), result.transitions.end(),
                          [](const auto &edge) { return edge.kind == "call_result"; }),
            2);
  EXPECT_TRUE(saw(result, "assignment", "label"));
  EXPECT_FALSE(result.limited);
}

TEST(NativeLifecycle, StartsAtAnExplicitLocalVariableAssignment) {
  const auto source = sq::parse_file("label.js", R"(function page() {
  let heading = "Welcome";
  const placard = heading;
  display(placard);
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto result = index.walk({"label.js", 2, 7, "heading"}, {"label.js", 4, 11, "placard"});
  ASSERT_TRUE(result.reached);
  ASSERT_EQ(result.visits.size(), 3U);
  EXPECT_EQ(result.visits[0].point.kind, "assignment");
  EXPECT_EQ(result.visits[1].point.symbol, "placard");
  EXPECT_EQ(result.visits[2].status, "destination");
}

TEST(NativeLifecycle, ReportsUnresolvedCallsAndDepthStops) {
  const auto source = sq::parse_file("labels.py", R"(def decorate(text):
    return text

def page(person):
    display(person)
    label = decorate(person)
)",
                                     "python");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto start = formal(source, 1, 0);
  const auto result = index.walk(start, {}, 1);
  EXPECT_TRUE(result.limited);
  EXPECT_TRUE(std::any_of(result.visits.begin(), result.visits.end(),
                          [](const auto &visit) { return visit.status == "unresolved"; }));
  EXPECT_TRUE(std::any_of(result.visits.begin(), result.visits.end(),
                          [](const auto &visit) { return visit.status == "depth_limit"; }));
  EXPECT_THROW(static_cast<void>(index.walk({"labels.py", 4, 1, "person"}, {})),
               std::invalid_argument);
}

TEST(NativeLifecycle, StopsRepeatedRecursiveBindings) {
  const auto source = sq::parse_file("labels.py", R"(def relay(person, repeat=False):
    if repeat:
        return person
    return relay(person, True)
)",
                                     "python");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto result = index.walk(formal(source, 0, 0), {});
  EXPECT_FALSE(result.limited);
  EXPECT_TRUE(std::any_of(result.visits.begin(), result.visits.end(),
                          [](const auto &visit) { return visit.status == "call_cycle"; }));
}

TEST(NativeLifecycle, NestedResultsBindOnlyAtTheExactEntireArgumentSite) {
  const auto source = sq::parse_file("labels.js", R"(function label(text) { return text; }
function display(title) { return title; }
function page(name, other) {
  display(label(name));
  display(label(other));
  display(label(name) + "!");
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto name = formal(source, 2, 0);
  EXPECT_TRUE(index.walk(name, argument(source, 2, 0, "label(name)")).reached);
  EXPECT_FALSE(index.walk(name, argument(source, 2, 2, "label(other)")).reached);
  EXPECT_FALSE(index.walk(name, argument(source, 2, 4, "label(name) + \"!\"")).reached);
  EXPECT_TRUE(index.walk(name, formal(source, 1, 0)).reached);
}

TEST(NativeLifecycle, MatchesNestedCallSpansAfterArgumentPreviewsAreShortened) {
  const auto long_call = "label(/*" + std::string(200, 'x') + "*/ name)";
  auto source = sq::parse_file("labels.js", "function label(text) { return text; }\n"
                                           "function first(value) { return value; }\n"
                                           "function second(value) { return value; }\n"
                                           "function page(name) { first(" + long_call +
                                           "); second(" + long_call + " + 'text'); }\n",
                               "javascript");
  ASSERT_FALSE(source.has_errors);
  auto &calls = source.functions.at(3).calls;
  ASSERT_EQ(calls.size(), 4U);
  for (std::size_t i : {0U, 2U}) {
    auto &argument = calls[i].arguments.at(0);
    argument.original_text_length = static_cast<sq::ByteOffset>(argument.text.size());
    // One prefix ends inside the nested call and one coincides with its exact span.
    argument.text.resize(i == 0 ? sq::lifecycle_preview_bytes + 1 : long_call.size());
  }

  const sq::LifecycleIndex index({source});
  EXPECT_TRUE(index.walk(formal(source, 3, 0), formal(source, 1, 0)).reached);
  EXPECT_FALSE(index.walk(formal(source, 3, 0), formal(source, 2, 0)).reached);
}

TEST(NativeLifecycle, AConstantNestedResultDoesNotForwardItsInput) {
  const auto source = sq::parse_file("labels.js", R"(function label(text) { return "fixed"; }
function display(title) { return title; }
function page(name) { display(label(name)); }
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  EXPECT_FALSE(index.walk(formal(source, 2, 0), formal(source, 1, 0)).reached);
}

TEST(NativeLifecycle, StopsAfterUnconditionalAndExhaustiveSiblingReturns) {
  const auto source = sq::parse_file("labels.js", R"(function display(title) { return title; }
function bare(name) { return; display(name); }
function exhausted(name, flag) {
  if (flag) { return; } else { return; }
  display(name);
}

function one(name, flag) {
  if (flag) {
    return;
  }
  display(name);
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  EXPECT_EQ(index.walk(formal(source, 1, 0), {}).visits.size(), 1U);
  EXPECT_EQ(index.walk(formal(source, 2, 0), {}).visits.size(), 1U);
  EXPECT_FALSE(index.walk(formal(source, 2, 0), argument(source, 2, 0, "name")).reached);
  EXPECT_TRUE(index.walk(formal(source, 3, 0), formal(source, 0, 0)).reached);

  const auto receivers = index.walk(formal(source, 0, 0), {});
  EXPECT_TRUE(std::any_of(receivers.visits.begin(), receivers.visits.end(), [](const auto &visit) {
    return visit.point.kind == "call_result" && visit.point.function == "one";
  }));
  EXPECT_FALSE(std::any_of(receivers.visits.begin(), receivers.visits.end(), [](const auto &visit) {
    return visit.point.function == "bare" || visit.point.function == "exhausted";
  }));
}

TEST(NativeLifecycle, AnUnobservedElifArmCanStillReachTheContinuation) {
  const auto source = sq::parse_file("labels.py", R"(def page(name, first, second):
    if first:
        return
    elif second:
        pass
    else:
        return
    display(name)
)",
                                     "python");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  EXPECT_TRUE(index.walk(formal(source, 0, 0), argument(source, 0, 0, "name")).reached);
}

TEST(NativeLifecycle, CompletesDirectCompoundAndConditionalReturnExpressions) {
  const auto source = sq::parse_file("labels.js", R"(function label(text) { return text; }
function display(title) { return title; }
function direct(name) {
  return display(label(name));
}
function compound(name) {
  return display(label(name)) +
         display(label(name));
  display(name);
}
function pick(name, flag) {
  return flag ? display(label(name)) : display(label(name));
  display(name);
}
)",
                                     "javascript");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto direct = index.walk(formal(source, 2, 0), {});
  EXPECT_TRUE(std::any_of(direct.visits.begin(), direct.visits.end(), [](const auto &visit) {
    return visit.point.kind == "return" && visit.point.function == "direct";
  }));
  for (const auto function : {3U, 4U}) {
    const auto result = index.walk(formal(source, function, 0), {});
    EXPECT_EQ(std::count_if(result.visits.begin(), result.visits.end(),
                            [](const auto &visit) {
                              return visit.point.kind == "parameter" &&
                                     visit.point.function == "display";
                            }),
              2);
  }
}

TEST(NativeLifecycle, PreservesCompiledCompoundReturnCallsBeforeTheExit) {
  const auto source = sq::parse_file("labels.cpp", R"(int label(int text) { return text; }
int display(int title) { return title; }
int page(int name) {
  return display(label(name)) +
         display(label(name));
  display(name);
}
)",
                                     "cpp");
  ASSERT_FALSE(source.has_errors);
  const sq::LifecycleIndex index({source});
  const auto result = index.walk(formal(source, 2, 0), {});
  EXPECT_EQ(std::count_if(result.visits.begin(), result.visits.end(),
                          [](const auto &visit) {
                            return visit.point.kind == "parameter" &&
                                   visit.point.function == "display";
                          }),
            2);
}
} // namespace
