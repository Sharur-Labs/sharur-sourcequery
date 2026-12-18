#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

namespace {
using sq::Value;

sq::Names callees(const sq::Result &result) {
  sq::Names names;
  for (const auto &row : result.rows) {
    names.push_back(std::get<std::string>(row[9]));
  }
  return names;
}

TEST(ReturnPaths, FollowsLibraryForwardersThroughAssignmentsWithoutInventingDefinitions) {
  sq::QueryEngine engine({sq::parse_file("app.cpp", R"(void emit(int item) {}
void publish(int title) { emit(title); }
void run(int x) {
  auto y = std::move(x);
  auto z = y;
  publish(std::forward<int>(z));
  z = 0;
  publish(z);
})", "cpp")});
  const auto result = engine.query("TRACE PARAMETER 'x' IN 'run'");
  ASSERT_EQ(callees(result), (sq::Names{"std::move", "std::forward<int>", "publish", "emit"}));
  EXPECT_EQ(result.rows[0][17], Value{"forwarded"});
  EXPECT_EQ(result.rows[1][17], Value{"forwarded"});
  EXPECT_EQ(result.rows[1][8], Value{"y -> z"});
  ASSERT_EQ(result.trace_rows[1].alias_sites.size(), 2U);
  EXPECT_EQ(result.trace_rows[1].alias_sites[0].line, 4);
  EXPECT_EQ(result.trace_rows[1].alias_sites[1].line, 5);
  EXPECT_EQ(engine.trace_parameter(result.trace_rows.front().origin_id).rows, result.rows);
  const auto filtered = engine.reader()->query("TRACE PARAMETER 'x' TO 'emit'");
  ASSERT_EQ(filtered.rows.size(), 1U);
  EXPECT_EQ(filtered.rows.front(), result.rows.back());
  const auto targets = engine.query("SELECT target_parameter_id FROM argument_links AS l "
                                    "JOIN arguments a ON a.id = l.argument_id "
                                    "JOIN calls c ON c.id = a.call_id WHERE c.callee = 'std::move'");
  ASSERT_EQ(targets.rows.size(), 1U);
  EXPECT_EQ(targets.rows.front()[0], Value{std::monostate{}});
  const auto life = engine.query("LIFECYCLE FROM 'app.cpp' LINE 3 COLUMN 14 "
                                 "TO 'app.cpp' LINE 1 COLUMN 15");
  ASSERT_FALSE(life.rows.empty());
  EXPECT_EQ(life.rows.front()[13], Value{"reached"});
}

TEST(ReturnPaths, TracksTheMatchingCallerAndPopsCompletedCallsBeforeReentry) {
  sq::QueryEngine engine({
      sq::parse_file("lib.cpp", R"(int selectValue(int first, int other) { return first; }
int convert(int v) { return selectValue(v, 0); }
void publish(int title) { show(title); })", "cpp"),
      sq::parse_file("main.cpp", R"(void run(int x) {
  publish(convert(convert(std::move(x))));
  discard(convert(0));
  ignore(selectValue(0, x));
})", "cpp")});
  const auto trace = engine.query("TRACE PARAMETER 'x' IN 'run' FILE 'main.cpp' TO 'show'");
  ASSERT_EQ(trace.rows.size(), 1U);
  EXPECT_EQ(trace.rows.front()[0], Value{std::int64_t{7}});
  EXPECT_EQ(trace.trace_rows.front().parent_chain,
            "std::move → convert → selectValue → convert → selectValue → publish");
  EXPECT_EQ(engine.query("TRACE PARAMETER 'x' TO 'show'").rows, trace.rows);
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' TO 'discard'").rows.empty());
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' TO 'ignore'").rows.empty());
}

TEST(ReturnPaths, KeepsUnresolvedResultsExplicitlySpeculative) {
  sq::QueryEngine engine({sq::parse_file("app.cpp", R"(void output(int title) { show(title); }
void run(int x) { output(external(x)); }
void other(int x) { auto ignored = external(x); output(7); }
int constant(int x) { return 42; }
void fixed(int x) { output(constant(x)); })", "cpp")});
  const auto result = engine.query("TRACE PARAMETER 'x' IN 'run'");
  ASSERT_EQ(callees(result), (sq::Names{"external", "output", "show"}));
  EXPECT_EQ(result.rows[0][17], Value{"unresolved"});
  EXPECT_EQ(result.rows[1][17], Value{"possible"});
  EXPECT_EQ(result.rows[2][17], Value{"possible"});
  const auto filtered = engine.query("TRACE PARAMETER 'x' IN 'run' TO 'show'");
  ASSERT_EQ(filtered.rows.size(), 1U);
  EXPECT_EQ(filtered.rows.front(), result.rows.back());
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' IN 'other' TO 'show'").rows.empty());
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' IN 'fixed' TO 'show'").rows.empty());
  const auto life = engine.query("LIFECYCLE FROM 'app.cpp' LINE 2 COLUMN 14 "
                                 "TO 'app.cpp' LINE 1 COLUMN 17");
  ASSERT_FALSE(life.rows.empty());
  EXPECT_EQ(life.rows.front()[13], Value{"not observed"});
}

TEST(ReturnPaths, TracksReturnedAliasesAcrossLanguages) {
  sq::QueryEngine engine({
      sq::parse_file("app.js", R"(function changed(p) { return p + '!' }
function apply(n) { return changed(n) }
function write(q) { log(q) }
function demo(x) { write(apply(x)) })", "javascript"),
      sq::parse_file("app.py", R"(def keep(p):
    label = p
    return label
def demo(x):
    value = keep(x)
    publish(value)
)", "python")});
  EXPECT_EQ(callees(engine.query("TRACE PARAMETER 'x' FILE 'app.js'")),
            (sq::Names{"apply", "changed", "write", "log"}));
  EXPECT_EQ(callees(engine.query("TRACE PARAMETER 'x' FILE 'app.py'")),
            (sq::Names{"keep", "publish"}));
}

TEST(ReturnPaths, IndexesDirectAndGeneratedLocalMacroBodiesAtTheirSourcePositions) {
  sq::QueryEngine engine({
      sq::parse_file("app.cpp", R"(void publish(int value) { show(value); }
#define SEND(a, b) publish((b))
void direct(int x, int y) { SEND(x, y); }
#define MAKE(name) void name(int v) { publish(v); }
MAKE(generated)
void run(int x) { generated(x); }
)", "cpp"),
      sq::parse_file("other.cpp", "void elsewhere(int x) { generated(x); SEND(x, x); }", "cpp")});
  const auto direct = engine.query("TRACE PARAMETER 'y' IN 'direct'");
  ASSERT_EQ(callees(direct), (sq::Names{"SEND", "publish", "show"}));
  EXPECT_EQ(direct.rows[1][12], Value{std::int64_t{2}});
  EXPECT_EQ(direct.trace_rows[1].argument_column, 28);
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' IN 'direct' TO 'show'").rows.empty());
  const auto generated = engine.query("TRACE PARAMETER 'x' IN 'run'");
  ASSERT_EQ(callees(generated), (sq::Names{"generated", "publish", "show"}));
  EXPECT_EQ(generated.rows[1][12], Value{std::int64_t{4}});
  const auto life = engine.query("LIFECYCLE FROM 'app.cpp' LINE 6 COLUMN 14 "
                                 "TO 'app.cpp' LINE 1 COLUMN 18");
  ASSERT_FALSE(life.rows.empty());
  EXPECT_EQ(life.rows.front()[13], Value{"reached"});
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' IN 'elsewhere' TO 'show'").rows.empty());
}

TEST(ReturnPaths, SkipsUncertainMacroDefinitions) {
  sq::QueryEngine engine({sq::parse_file("app.c", R"(void show(int v) {}
#define BEFORE(x) show(x)
#undef BEFORE
#define TWICE(x) show(x)
#define TWICE(x) show(0)
#ifdef ENABLED
#define CONDITIONAL(x) show(x)
#endif
#define INDIRECT(fn, x) fn(x)
#define PASTE(x) show(x ## _suffix)
void demo(int x) {
  BEFORE(x); TWICE(x); CONDITIONAL(x); INDIRECT(show, x); PASTE(x);
}
)", "c")});
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'x' IN 'demo' TO 'show'").rows.empty());
  EXPECT_EQ(engine.query("GRAPH FUNCTIONS").rows.size(), 2U);
}
} // namespace
