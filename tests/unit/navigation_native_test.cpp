#include "parser.hpp"
#include "sql.hpp"
#include "tree.hpp"

#include <gtest/gtest.h>

namespace {
using sq::Names;
using sq::QueryEngine;
using sq::QueryError;
using sq::Value;
using Rows = std::vector<std::vector<Value>>;
using Number = std::int64_t;

TEST(NativeNavigation, OrdersSymbolLookupsIdenticallyForSortedAndUnsortedReaders) {
  const std::string source =
      "function render(x) { first(x); second(x); }\nfunction render(x) { third(x); }";
  const auto a = sq::parse_file("a.js", source, "javascript");
  const auto b = sq::parse_file("b.js", source, "javascript");
  const auto sorted = QueryEngine({a, b}).reader();
  const auto reversed = QueryEngine({b, a}).reader();
  for (const std::string command : {"DEFINITIONS 'render'", "CALLS FROM 'render'"}) {
    const auto complete = reversed->query(command);
    ASSERT_EQ(complete.rows.size(), command.front() == 'D' ? 4U : 6U);
    EXPECT_EQ(sorted->query(command).rows, complete.rows);
    EXPECT_EQ(sorted->query(command + " LIMIT 3").rows,
              Rows(complete.rows.begin(), complete.rows.begin() + 3));
    EXPECT_TRUE(sorted->query(command + " LIMIT 0").rows.empty());
  }
}

TEST(NativeNavigation, FindsDefinitionsAtDistinctLocations) {
  QueryEngine engine({sq::parse_file("preview.js", "function greet() {}\n", "javascript"),
                      sq::parse_file("compose.js", "\nfunction greet() {}\n", "javascript")});

  const auto result = engine.query("-- sample\nDeFiNiTiOnS :name; /* trailing */",
                                   {{"name", std::string("greet")}});
  const Names columns{"path", "line", "column", "end_line", "function_name"};
  const Rows expected{{std::string("compose.js"), Number{2}, Number{1}, Number{2},
                       std::string("greet")},
                      {std::string("preview.js"), Number{1}, Number{1}, Number{1},
                       std::string("greet")}};
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_TRUE(engine.query("DEFINITIONS 'Greet'").rows.empty());
  EXPECT_TRUE(engine.query("DEFINITIONS 'greet' FILE './compose.js'").rows.empty());
  EXPECT_TRUE(engine.query("DEFINITIONS 'greet' LIMIT 0").rows.empty());
  EXPECT_EQ(engine.query("DEFINITIONS 'greet' LIMIT 1").rows, Rows{expected.front()});
}

TEST(NativeNavigation, MatchesWrittenCallsOnceWithAnyArgumentCount) {
  QueryEngine engine({sq::parse_file("renderer's.js", "function greet() {\n"
                                                     "  draw(); draw('Hello', 'world');\n"
                                                     "  screen.draw('Hello');\n"
                                                     "}\n",
                                    "javascript")});

  const Names columns{"path", "line", "column", "caller", "callee"};
  const auto incoming = engine.query("CALLS TO 'draw' FILE 'renderer''s.js';");
  EXPECT_EQ(incoming.columns, columns);
  const Rows expected{{std::string("renderer's.js"), Number{2}, Number{3}, std::string("greet"),
                       std::string("draw")},
                      {std::string("renderer's.js"), Number{2}, Number{11}, std::string("greet"),
                       std::string("draw")}};
  EXPECT_EQ(incoming.rows, expected);

  const auto outgoing = engine.query("CALLS FROM 'greet';");
  EXPECT_EQ(outgoing.columns, columns);
  auto all_calls = expected;
  all_calls.push_back({std::string("renderer's.js"), Number{3}, Number{3}, std::string("greet"),
                       std::string("screen.draw")});
  EXPECT_EQ(outgoing.rows, all_calls);
  EXPECT_EQ(engine.query("CALLS TO 'screen.draw'").rows, Rows{all_calls.back()});
  EXPECT_EQ(engine.query("CALL TO 'draw' FILE 'renderer''s.js';").rows, incoming.rows);
  EXPECT_EQ(engine.query("call from 'greet';").rows, outgoing.rows);
  EXPECT_FALSE(outgoing.trace);
}

TEST(NativeNavigation, RebindsFileScopedCallsAfterLimitedAndEmptyResults) {
  QueryEngine engine(
      {sq::parse_file("a.js", "function alpha() { draw(); draw(); }", "javascript"),
       sq::parse_file("empty.js", "", "javascript"),
       sq::parse_file("b.js", "function beta() { draw(); }", "javascript")});

  const auto lookup = [&](const std::string &path, Number limit) {
    return engine.query("CALLS TO :callee FILE :path LIMIT " + std::to_string(limit),
                        {{"callee", std::string("draw")}, {"path", path}});
  };
  EXPECT_EQ(lookup("a.js", 1).rows.size(), 1U);
  EXPECT_TRUE(lookup("empty.js", 10).rows.empty());
  const auto result = lookup("b.js", 10);
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(result.rows.front().front(), Value{std::string("b.js")});
  EXPECT_EQ(lookup("a.js", 10).rows.size(), 2U);
}

TEST(NativeNavigation, BroadLookupsContinueInPathOrderPastTheFirstFiles) {
  std::vector<sq::SourceFile> files;
  for (int file = 0; file < 1'024; ++file) {
    files.push_back(sq::parse_file("middle" + std::to_string(file) + ".js", "", "javascript"));
  }
  const std::string definition = "function repeat(value) { emit(value); }\n";
  std::string tail;
  for (int index = 0; index < 1'030; ++index) {
    tail += definition;
  }
  files.push_back(sq::parse_file("tail.js", tail, "javascript"));
  files.push_back(sq::parse_file("first.js", "\n" + definition, "javascript"));
  QueryEngine engine(std::move(files));

  for (const auto *query : {"DEFINITIONS 'repeat'", "CALLS TO 'emit'", "CALL FROM 'repeat'",
                            "LOCATE 'value'"}) {
    SCOPED_TRACE(query);
    const auto result = engine.query(query);
    EXPECT_TRUE(result.truncated);
    ASSERT_EQ(result.rows.size(), 1'000U);
    EXPECT_EQ(result.rows[0][0], Value{std::string("first.js")});
    EXPECT_EQ(result.rows[1][0], Value{std::string("tail.js")});
    EXPECT_EQ(result.rows[1][1], Value{Number{1}});
    EXPECT_EQ(result.rows.back()[1], Value{Number{999}});
  }

  const auto limited = engine.query("CALL TO 'emit' LIMIT 2");
  EXPECT_FALSE(limited.truncated);
  EXPECT_EQ(limited.rows, engine.query("SELECT files.path, calls.line, calls.column, "
                                       "functions.name AS caller, calls.callee "
                                       "FROM files JOIN functions ON functions.file_id = files.id "
                                       "JOIN calls ON calls.function_id = functions.id "
                                       "WHERE calls.callee = 'emit' "
                                       "ORDER BY files.path, calls.line, calls.column, calls.id "
                                       "LIMIT 2").rows);
}

TEST(NativeNavigation, ListsFilesAndFunctionSignaturesInSourceOrder) {
  QueryEngine engine({sq::parse_file("z.py", "def browse(label):\n    publish(label)\n", "python"),
                      sq::parse_file("app/main's.js", "function greet(zeta, alpha) {}\n"
                                                     "function stop() {} function start() {}\n",
                                     "javascript"),
                      sq::parse_file("app/config.js", "const active = true;\n", "javascript")});

  const Names columns{"path", "language", "line", "column", "function_name", "parameters"};
  const Rows expected{
      {"app/config.js", "javascript", std::monostate{}, std::monostate{}, std::monostate{},
       std::monostate{}},
      {"app/main's.js", "javascript", Number{1}, Number{1}, "greet", "(zeta, alpha)"},
      {"app/main's.js", "javascript", Number{2}, Number{1}, "stop", "()"},
      {"app/main's.js", "javascript", Number{2}, Number{20}, "start", "()"},
      {"z.py", "python", Number{1}, Number{1}, "browse", "(label)"}};
  const auto result = engine.query("overview; -- end");
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_EQ(engine.query("OVERVIEW LANGUAGE 'python';").rows, Rows{expected.back()});
  EXPECT_EQ(engine.query("OVERVIEW FILE 'app/main''s.js' LIMIT 1 OFFSET 1;").rows, Rows{expected[2]});
  EXPECT_EQ(engine.query("OVERVIEW LANGUAGE :lang FILE :file LIMIT 1 OFFSET 2;",
                         {{"lang", "javascript"}, {"file", "app/main's.js"}}).rows,
            Rows{expected[3]});
  EXPECT_TRUE(engine.query("OVERVIEW LANGUAGE 'python' FILE 'app/config.js'").rows.empty());
  EXPECT_TRUE(engine.query("OVERVIEW LIMIT 0 OFFSET 4").rows.empty());
  EXPECT_TRUE(engine.query("OVERVIEW LIMIT 1 OFFSET 5").rows.empty());
  EXPECT_TRUE(QueryEngine({}).query("OVERVIEW").rows.empty());
}

TEST(NativeNavigation, PagesBeyondTheResultCap) {
  std::string source;
  for (int index = 1; index <= 1'005; ++index) {
    source += "function read" + std::to_string(index) + "(value) {}\n";
  }
  QueryEngine engine({sq::parse_file("many.js", source, "javascript")});
  const auto capped = engine.query("OVERVIEW");
  const auto first = engine.query("OVERVIEW LIMIT 1000");
  const auto next = engine.query("OVERVIEW LIMIT 1000 OFFSET 1000");
  EXPECT_TRUE(capped.truncated);
  EXPECT_FALSE(first.truncated);
  EXPECT_FALSE(next.truncated);
  EXPECT_EQ(first.rows, capped.rows);
  ASSERT_EQ(first.rows.size(), 1'000U);
  ASSERT_EQ(next.rows.size(), 5U);
  EXPECT_EQ(first.rows.back()[4], sq::Value("read1000"));
  EXPECT_EQ(next.rows.front()[4], sq::Value("read1001"));
  EXPECT_EQ(next.rows.back()[4], sq::Value("read1005"));
}

TEST(NativeNavigation, SeeksAcrossSparseOverviewPagesAndLanguages) {
  std::vector<sq::SourceFile> files;
  for (int index = 599; index >= 0; --index) {
    const auto path = "path" + std::to_string(1'000 + index);
    if (index % 2 == 0) {
      const auto *source = index % 6 == 0 ? "" : "function first() {} function next(a, b) {}\n";
      files.push_back(sq::parse_file(path + ".js", source, "javascript"));
    } else {
      files.push_back(sq::parse_file(path + ".py", "def one(x): pass\n", "python"));
    }
  }
  const auto reader = QueryEngine(std::move(files)).reader();
  for (const std::string language : {"", "javascript", "python", "missing"}) {
    const auto command = language.empty() ? "OVERVIEW" : "OVERVIEW LANGUAGE '" + language + "'";
    const auto all = reader->query(command);
    ASSERT_FALSE(all.truncated);
    for (const Number offset : {0, 127, 128, 129, 254, 256, 285, 300, 420, 700, 701, 799, 800}) {
      SCOPED_TRACE(command + " OFFSET " + std::to_string(offset));
      const auto page = reader->query(command + " LIMIT 3 OFFSET " + std::to_string(offset));
      const auto begin = std::min(all.rows.size(), static_cast<std::size_t>(offset));
      const auto end = std::min(all.rows.size(), begin + 3);
      EXPECT_EQ(page.columns, all.columns);
      EXPECT_EQ(page.rows, Rows(all.rows.begin() + begin, all.rows.begin() + end));
      EXPECT_FALSE(page.truncated);
      EXPECT_TRUE(page.full_text);
    }
  }
  EXPECT_TRUE(reader->query("OVERVIEW LIMIT 1 OFFSET 9223372036854775807").rows.empty());
}

TEST(NativeNavigation, CountsEachIndexedFileDefinitionAndCallOnce) {
  QueryEngine engine(
      {sq::parse_file("greetings.py", "def show():\n    print('Hello')\n", "python"),
       sq::parse_file("compose.js", "function greet() { draw(); draw('Hello'); }\n"
                                   "function display() {}\n",
                      "javascript"),
       {"partial.js", "javascript", {}, true, {}, {}}});

  const auto result = engine.query("overview summary; -- end");
  const Names columns{"language", "files", "definitions", "call_sites", "files_with_parse_errors"};
  const Rows expected{{std::string("javascript"), Number{2}, Number{2}, Number{2}, Number{1}},
                      {std::string("python"), Number{1}, Number{1}, Number{1}, Number{0}}};
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_TRUE(QueryEngine({}).query("OVERVIEW SUMMARY").rows.empty());
}

TEST(NativeNavigation, RejectsMalformedStatementsAndKeepsQuotedDataLiteral) {
  QueryEngine engine({});
  for (const auto *input : {"DEFINITIONS greet", "DEFINITIONS :missing", "CALLS 'draw'",
                            "CALLS TO 'draw' LIMIT -1", "CALLS FROM 'greet' LIMIT 1 FILE 'app.js'",
                            "CALLS TO 'draw' LIMIT 9223372036854775808", "OVERVIEW SUMMARY LIMIT 1",
                            "OVERVIEW FILE ''", "OVERVIEW LANGUAGE python", "OVERVIEW OFFSET 1",
                            "OVERVIEW LIMIT 1 OFFSET -1", "OVERVIEW LIMIT 1 OFFSET 9223372036854775808",
                            "OVERVIEW; SELECT 1", "DEFINITIONS 'greet' FILE 'unterminated"}) {
    SCOPED_TRACE(input);
    EXPECT_THROW(engine.query(input), QueryError);
  }
  EXPECT_THROW(engine.query("CALLS TO :name", {{"name", Number{1}}}), QueryError);
  EXPECT_THROW(engine.query("OVERVIEW FILE :path", {{"path", std::string("app.js\0extra", 12)}}),
               QueryError);
  EXPECT_THROW(engine.query("DEFINITIONS '" + std::string(100'000, 'a') + "'"), QueryError);
  EXPECT_TRUE(engine.query("CALLS TO 'draw''; SELECT 1; --';").rows.empty());
  EXPECT_TRUE(engine.query("OVERVIEW FILE 'app.js''; SELECT 1; --';").rows.empty());
  const Rows expected{{Number{1}}};
  EXPECT_EQ(engine.query("SELECT 1").rows, expected);
}

TEST(NativeNavigation, RejectsEmptyAndNullByteFilePaths) {
  QueryEngine engine({sq::parse_file("app.js", "function greet() { draw(); }", "javascript")});
  for (const std::string query : {"DEFINITIONS 'greet'", "CALLS TO 'draw'", "CALLS FROM 'greet'"}) {
    SCOPED_TRACE(query);
    EXPECT_THROW(engine.query(query + " FILE ''"), QueryError);
    EXPECT_THROW(engine.query(query + " FILE :path", {{"path", std::string("app.js\0extra", 12)}}),
                 QueryError);
    EXPECT_TRUE(engine.query(query + " FILE 'missing.js'").rows.empty());
    EXPECT_EQ(engine.query(query + " FILE 'app.js'").rows.size(), 1U);
  }
}

TEST(NativeNavigation, LocatesExactParameterUsesAndTheirNearestCallArguments) {
  QueryEngine engine({sq::parse_file("app.js", R"js(function present(name) {
  const copy = name;
  outer(name + inner(name, name), copy);
  if (name) return copy;
  name = 0;
  after(name);
  {
    earlier(name);
    let name = name || 1;
    hidden(name);
  }
  obj.name;
  other('name', long_name);
  function nested(name) { child(name); }
  name();
})js",
                                    "javascript")});
  const Value null = std::monostate{};
  const auto use = [&](Number line, Number column, Value callee, Value argument,
                       std::string via = "") {
    return std::vector<Value>{std::string("app.js"), line, column,
                              std::string(line == 14 ? "nested" : "present"),
                              std::string("name"), std::move(callee), std::move(argument),
                              std::move(via)};
  };
  const Rows expected{use(2, 16, null, null),
                      use(3, 9, std::string("outer"), Number{1}),
                      use(3, 22, std::string("inner"), Number{1}),
                      use(3, 28, std::string("inner"), Number{2}),
                      use(3, 35, std::string("outer"), Number{2}, "copy"),
                      use(4, 7, null, null),
                      use(4, 20, null, null, "copy"),
                      use(6, 9, std::string("after"), Number{1}),
                      use(14, 33, std::string("child"), Number{1}),
                      use(15, 3, null, null)};
  const Names columns{"path", "line", "column", "function_name", "parameter", "callee",
                      "argument_position", "via"};
  const auto result = engine.query("-- exact literal\nLoCaTe ':name'; /* end */");
  EXPECT_EQ(result.columns, columns);
  EXPECT_EQ(result.rows, expected);
  EXPECT_EQ(engine.query("LOCATE 'name'").rows, expected);
  EXPECT_EQ(engine.query("LOCATE :symbol", {{"symbol", std::string("name")}}).rows, expected);
  EXPECT_TRUE(engine.query("LOCATE 'Name'").rows.empty());
  EXPECT_TRUE(engine.query("LOCATE 'na'").rows.empty());
  EXPECT_TRUE(engine.query("LOCATE 'copy'").rows.empty());
  EXPECT_TRUE(engine.query("LOCATE 'name''; SELECT 1; --'").rows.empty());
}

TEST(NativeNavigation, LabelsParameterUsesAtTheirSourceCoordinates) {
  QueryEngine engine({sq::parse_file("app.js", "function present(name) {\n"
                                               "  show(name);\n"
                                               "  return name;\n"
                                               "}\n",
                                    "javascript")});
  const auto rules = sq::parse_rules(
      "RULE 'parameter-use' WHEN BUILTIN = 'LOCATE' EMIT 'Review the use';", "navigation.sq");
  const auto result = engine.query("LOCATE 'name'");
  std::vector<std::pair<Number, Number>> positions;
  sq::visit_rule_labels(result, rules, [&](const sq::RuleLabel &label) {
    EXPECT_EQ(label.name, "parameter-use");
    EXPECT_EQ(label.path, "app.js");
    positions.emplace_back(label.line, label.column);
  });
  const std::vector<std::pair<Number, Number>> expected{{2, 8}, {3, 10}};
  EXPECT_EQ(positions, expected);
}

TEST(NativeNavigation, LocatesParameterUseAcrossSupportedGrammars) {
  struct Sample {
    const char *language;
    const char *source;
  };
  for (const auto &sample : {
           Sample{"c", "int show(int item) { int copy = item; return f(item + item, copy); }"},
           Sample{"cpp", "int show(int item) { auto copy = item; return f(item + item, copy); }"},
           Sample{"go", "package p\nfunc show(item int) int { copy := item; return f(item + item, copy) }"},
           Sample{"rust", "fn show(item: i32) -> i32 { let copy = item; f(item + item, copy) }"},
           Sample{"typescript", "function show(item: number) { const copy = item; return f(item + item, copy); }"},
           Sample{"tsx", "function show(item: number) { const copy = item; return <A>{f(item + item, copy)}</A>; }"},
           Sample{"python", "def show(item):\n    copy = item\n    return f(item + item, option=copy)\n"},
       }) {
    SCOPED_TRACE(sample.language);
    auto file = sq::parse_file("entry", sample.source, sample.language);
    EXPECT_FALSE(file.has_errors);
    QueryEngine engine({std::move(file)});
    const auto result = engine.query("LOCATE ':item'");
    ASSERT_EQ(result.rows.size(), 4U);
    EXPECT_EQ(result.rows[0][5], Value{std::monostate{}});
    EXPECT_EQ(result.rows[1][5], Value{std::string("f")});
    EXPECT_EQ(result.rows[1][6], Value{Number{1}});
    EXPECT_EQ(result.rows[2][6], Value{Number{1}});
    EXPECT_EQ(result.rows[3][6], Value{Number{2}});
    EXPECT_EQ(result.rows[3][7], Value{std::string("copy")});
  }
}

TEST(NativeNavigation, ExcludesUnrelatedBindingsInCxxAndPython) {
  QueryEngine engine({sq::parse_file("show.cpp", R"cpp(void show(int value) {
  use(value);
  {
    int value = wrap(value);
    use(value);
  }
  use(::value, object.value, value);
})cpp",
                                    "cpp"),
                      sq::parse_file("show.py", R"py(def show(value):
    use([value for value in value])
    use([keep(value) for value in some])
    use(value=value)
    use(obj.value)
    return value
)py",
                                     "python")});
  const auto result = engine.query("LOCATE 'value'");
  const auto use = [](std::string path, Number line, Number column, Value callee, Value argument) {
    return std::vector<Value>{std::move(path), line, column, std::string("show"),
                              std::string("value"), std::move(callee), std::move(argument),
                              std::string{}};
  };
  const Rows expected{use("show.cpp", 2, 7, std::string("use"), Number{1}),
                      use("show.cpp", 7, 30, std::string("use"), Number{3}),
                      use("show.py", 2, 29, std::string("use"), Number{1}),
                      use("show.py", 4, 15, std::string("use"), Number{1}),
                      use("show.py", 6, 12, std::monostate{}, std::monostate{})};
  EXPECT_EQ(result.rows, expected);
}

TEST(NativeNavigation, GoDistinguishesFormalUpdatesFromNestedShortDeclarations) {
  QueryEngine engine({sq::parse_file("app.go", R"go(package app
func show(name int) {
  name, other := reset()
  use(name, other)
  {
    name := other
    hidden(name)
  }
  useAgain(name)
}
)go",
                                    "go")});
  const auto result = engine.query("LOCATE 'name'");
  ASSERT_EQ(result.rows.size(), 2U);
  EXPECT_EQ(result.rows[0][5], Value{std::string("use")});
  EXPECT_EQ(result.rows[1][5], Value{std::string("useAgain")});
}
} // namespace
