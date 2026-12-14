#include "parser.hpp"
#include "sql.hpp"
#include "tree.hpp"

#include <gtest/gtest.h>

#include <sstream>

namespace {
using Int = std::int64_t;

std::string render(const sq::Result &result) {
  std::ostringstream output;
  sq::print_tree(output, result);
  return output.str();
}

sq::Result cross_result() {
  sq::Result result;
  result.trace = true;
  result.cross_trace = true;
  result.columns = {"origin_path", "origin_function", "origin_parameter",  "path",
                    "callee",      "call_line",       "argument_position", "argument",
                    "via",         "target_path",     "target_function",   "target_parameter",
                    "target_line", "status"};
  return result;
}

TEST(NativeTree, LocalOriginsAndSameLineCallsRemainDistinct) {
  sq::Result result;
  result.trace = true;
  result.columns = {"path",   "function_name",     "parameter", "via",
                    "callee", "argument_position", "argument",  "call_line"};
  result.rows = {
      {"catalog.py", "browse", "label", "caption", "display", Int{1}, "caption", Int{5}},
      {"catalog.py", "browse", "label", "", "display", Int{1}, "label", Int{5}},
      {"catalog.py", "browse", "label", "", "display", Int{1}, "label", Int{11}},
  };
  result.trace_rows = {{1, 3, 1, 5, "12", ""}, {1, 3, 1, 23, "13", ""}, {2, 10, 1, 5, "14", ""}};

  EXPECT_EQ(render(result), R"(catalog.py:3:1 browse(label)
├─ display ← argument 1: caption
│  at catalog.py:5:5  via caption
└─ display ← argument 1: label
   at catalog.py:5:23
catalog.py:10:1 browse(label)
└─ display ← argument 1: label
   at catalog.py:11:5
)");
}

TEST(NativeTree, BranchesShareAncestorsAndKeepCallEvidenceAndCycleStatus) {
  auto result = cross_result();
  result.rows = {
      {"catalog.py", "browse", "label", "catalog.py", "format", Int{4}, Int{2}, "caption",
       "caption", "labels.py", "format_label", "text", Int{3}, "resolved"},
      {"catalog.py",
       "browse",
       "label",
       "catalog.py",
       "preview",
       Int{5},
       Int{1},
       "label",
       "",
       {},
       {},
       {},
       {},
       "unresolved"},
      {"catalog.py", "browse", "label", "labels.py", "display", Int{5}, Int{1}, "text", "",
       "screen.py", "display", "message", Int{2}, "terminal"},
      {"catalog.py", "browse", "label", "labels.py", "browse", Int{6}, Int{1}, "text", "",
       "catalog.py", "browse", "label", Int{1}, "cycle"},
  };
  result.trace_rows = {{1, 1, 1, 5, "12", ""},
                       {1, 1, 1, 5, "13", ""},
                       {1, 1, 1, 5, "12/14", "format"},
                       {1, 1, 1, 5, "12/15", "format"}};

  EXPECT_EQ(render(result), R"(catalog.py:1:1 browse(label)
├─ labels.py:3 format_label(text) ← argument 2: caption [resolved]
│  at catalog.py:4:5  call format  via caption
│  ├─ screen.py:2 display(message) ← argument 1: text [terminal]
│  │  at labels.py:5:5
│  └─ catalog.py:1 browse(label) ← argument 1: text [cycle]
│     at labels.py:6:5
└─ preview ← argument 1: label [unresolved]
   at catalog.py:5:5
)");
}

TEST(NativeTree, FilteredBranchesRetainEarlierCalleesAndEscapeSourceText) {
  auto result = cross_result();
  result.rows = {
      {"catalog.py",
       "browse",
       "label",
       "screen.py",
       "display",
       Int{7},
       Int{1},
       "label\n+ \x1b[31m",
       "",
       {},
       {},
       {},
       {},
       "unresolved"},
      {"catalog.py",
       "browse",
       "label",
       "screen.py",
       "display",
       Int{9},
       Int{1},
       "label",
       "",
       {},
       {},
       {},
       {},
       "unresolved"},
  };
  result.trace_rows = {{1, 1, 1, 8, "12/13/14", "forward → decorate"},
                       {1, 1, 1, 8, "12/13/15", "forward → decorate"}};

  EXPECT_EQ(render(result), R"(catalog.py:1:1 browse(label)
└─ … [earlier hops omitted] forward → decorate
   ├─ display ← argument 1: label\x0a+ \x1b[31m [unresolved]
   │  at screen.py:7:8
   └─ display ← argument 1: label [unresolved]
      at screen.py:9:8
)");
}

TEST(NativeTree, FilteredRoutesDistinguishTwoArgumentsOfTheSameCall) {
  const auto source = R"(def greet(x):
    handle(x, x)

def handle(a, b):
    paint(a+b)
)";
  sq::QueryEngine engine({sq::parse_file("app.py", source, "python")});
  const auto result = engine.query("TRACE PARAMETER 'x' IN 'greet' TO 'paint' DEPTH 3");

  EXPECT_EQ(render(result), R"(app.py:1:1 greet(x)
├─ … [earlier hops omitted] handle
│  └─ paint ← argument 1: a+b [unresolved]
│     at app.py:5:5
│     path app.py:2:5[argument 1] -> app.py:5:5[argument 1]
└─ … [earlier hops omitted] handle
   └─ paint ← argument 1: a+b [unresolved]
      at app.py:5:5
      path app.py:2:5[argument 2] -> app.py:5:5[argument 1]
)");
}

TEST(NativeTree, EmptyLimitedAndTruncatedResultsUseDifferentNotices) {
  sq::Result result;
  EXPECT_EQ(render(result), "No matching hops.\n");

  result.trace_limited = true;
  EXPECT_EQ(render(result), "Trace limited by LIMIT.\n");

  result.trace_limited = false;
  result.truncated = true;
  EXPECT_TRUE(render(result).empty());
}
} // namespace
