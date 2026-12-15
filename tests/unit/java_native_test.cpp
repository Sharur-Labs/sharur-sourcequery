#include "cli.hpp"
#include "flow.hpp"
#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <sstream>

namespace {
using sq::Names;
using Number = std::int64_t;
using sq::Value;

TEST(NativeJava, DiscoversJavaAndQueriesTheExample) {
  EXPECT_EQ(sq::language_for("src/package-info.JAVA"), "java");
  EXPECT_TRUE(sq::language_for("src/module.java.txt").empty());

  std::ostringstream errors;
  const auto files = sq::discover(std::filesystem::path("examples/java"), errors);
  EXPECT_TRUE(errors.str().empty()) << errors.str();
  ASSERT_EQ(files.size(), 2U);
  EXPECT_EQ(files[0].package, "demo.app");
  EXPECT_EQ(files[1].package, "demo.format");
  EXPECT_FALSE(files[0].has_errors);
  EXPECT_FALSE(files[1].has_errors);

  sq::QueryEngine engine(files);
  const auto overview = engine.query("OVERVIEW SUMMARY");
  ASSERT_EQ(overview.rows.size(), 1U);
  EXPECT_EQ(overview.rows[0],
            (std::vector<Value>{"java", Number{2}, Number{3}, Number{3}, Number{0}}));

  EXPECT_EQ(engine.query("DEFINITIONS 'greet'").rows.size(), 1U);
  EXPECT_EQ(engine.query("CALLS FROM 'render' FILE 'demo/app/Greeter.java'").rows.size(), 1U);
  EXPECT_EQ(engine.query("CALLS TO 'Formatter.display'").rows.size(), 1U);
  const auto trace = engine.query("TRACE PARAMETER 'name' IN 'greet' FILE 'demo/app/Greeter.java'");
  ASSERT_EQ(trace.rows.size(), 3U);
  EXPECT_EQ(trace.rows.back()[1], Value{"demo/app/Greeter.java"});
  EXPECT_EQ(trace.rows.back()[9], Value{"System.out.println"});
}

TEST(NativeJava, IndexesTypedParametersConstructorsAndNestedDefinitions) {
  const auto file = sq::parse_file("Packet.java", R"java(
package sample /* comment */ . packet;
record Packet<T>(T value, int count) {
  Packet { this.validate(value, count); }
  private void validate(Packet<T> this, @Input T data, int... rest) {}
  class Inner {
    Inner(String label) {
      super();
      inspect(new String(label));
    }
    void inspect(String text) { inspect(this.text(text)); }
    String text(String input) { return input; }
  }
}
interface Endpoint { void handle(String request); }
)java",
                                   "java");
  EXPECT_FALSE(file.has_errors);
  EXPECT_EQ(file.package, "sample.packet");
  ASSERT_EQ(file.functions.size(), 6U);
  const auto &constructor = file.functions[0];
  EXPECT_EQ(constructor.name, "Packet");
  ASSERT_EQ(constructor.parameters.size(), 2U);
  EXPECT_EQ(constructor.parameters[0].name, "value");
  EXPECT_EQ(constructor.parameters[0].line, 3);
  ASSERT_EQ(constructor.calls.size(), 1U);
  EXPECT_EQ(constructor.calls[0].callee, "this.validate");
  EXPECT_EQ(constructor.calls[0].arguments[1].identifiers, Names{"count"});

  const auto &validate = file.functions[1];
  ASSERT_EQ(validate.parameters.size(), 2U);
  EXPECT_EQ(validate.parameters[0].name, "data");
  EXPECT_EQ(validate.parameters[0].position, 1);
  EXPECT_EQ(validate.parameters[1].name, "rest");
  EXPECT_EQ(validate.parameters[1].kind, sq::BindingKind::variadic_positional);
  EXPECT_TRUE(validate.file_local);

  const auto &inner = file.functions[2];
  EXPECT_EQ(inner.scope, "Packet::Inner");
  ASSERT_EQ(inner.calls.size(), 3U);
  EXPECT_EQ(inner.calls[0].callee, "super");
  EXPECT_EQ(inner.calls[1].callee, "inspect");
  EXPECT_EQ(inner.calls[2].callee, "new String");
  EXPECT_EQ(inner.calls[2].arguments[0].identifiers, Names{"label"});

  const auto &returned = file.functions[4].returns;
  ASSERT_EQ(returned.size(), 1U);
  EXPECT_EQ(returned[0].identifiers, Names{"input"});
  EXPECT_EQ(file.functions.back().parameters[0].name, "request");
  EXPECT_TRUE(file.functions.back().calls.empty());
}

TEST(NativeJava, ResolvesImportsAndAritiesAndKeepsOtherCallsVisible) {
  const std::vector<sq::SourceFile> files{sq::parse_file("Start.java", R"java(
package start;
import helpers.Output;
import static helpers.Output.forward;
class Start {
  void start(String source, Output instance) {
    String alias = source;
    local(alias);
    this.local(alias, alias);
    this.choose(alias);
    Output.destination(alias);
    helpers.Output.destination(alias);
    Output.instance(alias);
    Output.hidden(alias);
    instance.destination(alias);
    forward(alias);
    {
      Output Output = instance;
      Output.destination(alias);
    }
    Output.destination(alias);
    vararg(alias, alias, alias);
    Output vararg = instance;
    vararg.destination(alias);
    notIndexed(alias);
  }
  void local(String first) {}
  void local(String first, String second) {}
  void choose(String chosen) {}
  void choose(Object reachable) {}
  void vararg(String fixed, String... tail) {}
}
)java",
                                                         "java"),
                                          sq::parse_file("Output.java", R"java(
package helpers;
public class Output {
  public static void destination(String input) {}
  public static void forward(String payload) {}
  public void instance(String value) {}
  private static void hidden(String value) {}
}
)java",
                                                         "java")};
  EXPECT_FALSE(files[0].has_errors);
  EXPECT_FALSE(files[1].has_errors);
  const auto &origin = files[0].functions.front();
  const auto flows = sq::flows(origin);
  ASSERT_FALSE(flows.empty());
  EXPECT_EQ(flows.front().parameter->name, "source");
  EXPECT_EQ(flows.front().via, Names{"alias"});

  std::vector<std::string> statuses;
  sq::visit_links(files, [&](const sq::Link &link) {
    statuses.push_back(link.target != nullptr ? link.target->name : link.status);
  });
  EXPECT_EQ(statuses,
            (Names{"first", "first", "second", "ambiguous", "input", "input", "unresolved",
                   "unresolved", "unsupported", "payload", "unsupported", "input", "fixed",
                   "unmapped", "unmapped", "unsupported", "unresolved"}));
}

TEST(NativeJava, PrefersLexicalTypesAndAvoidsCrossModuleGuesses) {
  const std::vector<sq::SourceFile> files{sq::parse_file("first/Greeter.java", R"java(
package example;
import external.Output;
class Greeter {
  void greet(String source) { this.local(source); Output.send(source); }
  void local(String first) {}
  static void log(String first) {}
  static class Output { static void send(String nested) {} }
}
)java",
                                                         "java"),
                                          sq::parse_file("second/Greeter.java", R"java(
package example;
class Greeter { void local(String second) {} static void log(String one, String two) {} }
)java",
                                                         "java"),
                                          sq::parse_file("external/Output.java", R"java(
package external;
public class Output { public static void send(String imported) {} }
)java",
                                                         "java"),
                                          sq::parse_file("third/Caller.java", R"java(
package example;
class Caller { void start(String source) { Greeter.log(source); } }
)java",
                                                         "java")};
  for (const auto &file : files) {
    EXPECT_FALSE(file.has_errors);
  }

  std::vector<std::string> statuses;
  sq::visit_links(files, [&](const sq::Link &link) {
    statuses.push_back(link.target != nullptr ? link.target->name : link.status);
  });
  EXPECT_EQ(statuses, (Names{"first", "nested", "ambiguous"}));
}

TEST(NativeJava, KeepsCallsInLocalAndAnonymousClassesSeparate) {
  const auto file = sq::parse_file("Tasks.java", R"java(
class Tasks {
  void start(String value) {
    class Local { void consume(String value) { record(value); } }
    new Object() { void consume(String value) { record(value); } };
    Runnable task = () -> record(value);
    record(value);
  }
  void record(String item) {}
}
)java",
                                   "java");
  EXPECT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 4U);
  ASSERT_EQ(file.functions[0].calls.size(), 2U);
  EXPECT_EQ(file.functions[0].calls[0].callee, "new Object");
  EXPECT_EQ(file.functions[0].calls[1].callee, "record");
  for (const auto index : {1U, 2U}) {
    const auto &method = file.functions[index];
    EXPECT_FALSE(method.eligible);
    ASSERT_EQ(method.calls.size(), 1U);
    EXPECT_EQ(method.calls[0].callee, "record");
    EXPECT_FALSE(method.calls[0].supported);
  }
}
} // namespace
