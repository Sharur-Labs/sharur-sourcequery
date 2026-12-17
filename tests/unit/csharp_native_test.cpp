#include "flow.hpp"
#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace {
TEST(NativeCSharp, ExtractsDefinitionsAndWrittenCallsWithTheirSourceLocations) {
  EXPECT_EQ(sq::language_for("src/Hello.CS"), "csharp");
  EXPECT_TRUE(sq::language_for("project.csproj").empty());

  const auto file = sq::parse_file("Hello.cs", R"(namespace Sample.UI {
  class Outer {
    class Inner {
      string Render(string @label, params object[] rest) {
        string Decorate(string value) => Print(value);
        return RenderText<string>(label: @label, extra: rest.Length);
      }
    }
  }
}
)", "csharp");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 2U);
  const auto &render = file.functions[0];
  EXPECT_EQ(render.name, "Render");
  EXPECT_EQ(render.scope, "Sample::UI::Outer::Inner");
  EXPECT_EQ(render.line, 4);
  EXPECT_EQ(render.column, 7);
  EXPECT_EQ(render.end_line, 7);
  ASSERT_EQ(render.parameters.size(), 2U);
  EXPECT_EQ(render.parameters[0].name, "label");
  EXPECT_EQ(render.parameters[0].position, 1);
  EXPECT_EQ(render.parameters[1].name, "rest");
  EXPECT_EQ(render.parameters[1].kind, sq::BindingKind::variadic_positional);
  ASSERT_EQ(render.calls.size(), 1U);
  const auto &call = render.calls[0];
  EXPECT_EQ(call.callee, "RenderText<string>");
  EXPECT_EQ(call.line, 6);
  ASSERT_EQ(call.arguments.size(), 2U);
  EXPECT_EQ(call.arguments[0].text, "label: @label");
  EXPECT_EQ(sq::argument_keyword(call.arguments[0]), "label");
  EXPECT_EQ(call.arguments[0].identifiers, sq::Names{"label"});
  EXPECT_EQ(call.arguments[1].identifiers, sq::Names{"rest"});
  ASSERT_EQ(file.functions[1].calls.size(), 1U);
  EXPECT_EQ(file.functions[1].calls[0].callee, "Print");
}

TEST(NativeCSharp, NavigatesCrossFileStaticCallsAndTracesNamedArguments) {
  sq::QueryEngine engine({
      sq::parse_file("Greeter.cs", R"(namespace Sample.UI;
static class Greeter {
  public static string Welcome(string name) {
    var label = name;
    return Formatter.Format(prefix: "Hello", recipient: label);
  }
}
)", "csharp"),
      sq::parse_file("Formatter.cs", R"(namespace Sample.UI {
  static class Formatter {
    public static string Format(string recipient, string prefix) => prefix + recipient;
  }
}
)", "csharp")});

  EXPECT_EQ(engine.query("DEFINITIONS 'Format'").rows.size(), 1U);
  EXPECT_EQ(engine.query("CALLS FROM 'Welcome'").rows.size(), 1U);
  EXPECT_EQ(engine.query("CALLS TO 'Formatter.Format'").rows.size(), 1U);
  EXPECT_EQ(engine.query("SELECT COUNT(*) FROM argument_links WHERE status = 'resolved'")
                .rows[0][0],
            sq::Value{std::int64_t{2}});
  const auto result = engine.query("TRACE PARAMETER 'name' IN 'Welcome' TO 'Formatter.Format'");
  ASSERT_EQ(result.rows.size(), 1U);
  const auto &row = result.rows.front();
  EXPECT_NE(std::find(row.begin(), row.end(), sq::Value{std::string("recipient")}), row.end());
}

TEST(NativeCSharp, IndexesObjectInitializersWithAndWithoutParentheses) {
  auto file = sq::parse_file("Test.cs", R"(class F {
  public string Name;
  public object Make(string value) { return new F { Name = value }; }
  public object MakeExplicit(string value) => new F() { Name = value };
}
)", "csharp");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 2U);
  for (const auto &function : file.functions) {
    ASSERT_EQ(function.calls.size(), 1U);
    EXPECT_EQ(function.calls.front().callee, "new F");
    EXPECT_TRUE(function.calls.front().arguments.empty());
  }

  sq::QueryEngine engine({std::move(file)});
  const auto calls = engine.query("CALLS FROM 'Make'");
  ASSERT_EQ(calls.rows.size(), 1U);
  EXPECT_EQ(calls.rows.front().back(), sq::Value{"new F"});
  EXPECT_EQ(engine.query("OVERVIEW FILE 'Test.cs'").rows.size(), 2U);
}

TEST(NativeCSharp, IndexesRecordsWithoutBodies) {
  auto file = sq::parse_file("Event.cs", R"(public record Event(string Name);
public record struct Result(int Code);
)", "csharp");
  ASSERT_FALSE(file.has_errors);
  EXPECT_TRUE(file.functions.empty());
  sq::QueryEngine engine({std::move(file)});
  const auto overview = engine.query("OVERVIEW");
  ASSERT_EQ(overview.rows.size(), 1U);
  EXPECT_EQ(overview.rows.front()[0], sq::Value{"Event.cs"});
  EXPECT_EQ(overview.rows.front()[1], sq::Value{"csharp"});
}

TEST(NativeCSharp, TracesCallArgumentsWithoutAssumingTheyReachTheResult) {
  auto file = sq::parse_file("App.cs", R"(class App {
  static int Ignore(int input) => 0;
  static int Keep(int input) => input;
  static void Show(int item) {}
  static void Consume(Wrapper item) {}
  static void Caller(int value) {
    Show(Ignore(value));
    var alias = Ignore(value);
    Show(alias);
    var kept = Keep(value);
    Show(kept);
    Consume(new Wrapper(value));
  }
}
class Wrapper {
  public Wrapper(int item) {}
}
)", "csharp");
  ASSERT_FALSE(file.has_errors);
  sq::QueryEngine engine({std::move(file)});
  EXPECT_EQ(engine.query("CALLS FROM 'Caller'").rows.size(), 8U);
  EXPECT_EQ(engine.query("TRACE PARAMETER 'value' IN 'Caller' TO 'Ignore'").rows.size(), 2U);
  EXPECT_EQ(engine.query("TRACE PARAMETER 'value' IN 'Caller' TO 'new Wrapper'").rows.size(), 1U);
  const auto shown = engine.query("TRACE PARAMETER 'value' IN 'Caller' TO 'Show'");
  ASSERT_EQ(shown.rows.size(), 1U);
  EXPECT_EQ(shown.rows.front()[11], sq::Value{"kept"});
  EXPECT_EQ(shown.trace_rows.front().parent_chain, "Keep");
  EXPECT_TRUE(engine.query("TRACE PARAMETER 'value' IN 'Caller' TO 'Consume'").rows.empty());
  EXPECT_EQ(engine.query("LOCATE 'value'").rows.size(), 4U);

  const auto lifecycle = [&](const char *target) {
    return engine.query(std::string("LIFECYCLE FROM 'App.cs' LINE 6 COLUMN 26 ") + target)
        .rows.front()[13];
  };
  EXPECT_EQ(lifecycle("TO 'App.cs' LINE 9 COLUMN 10 SYMBOL 'alias'"), sq::Value{"not observed"});
  EXPECT_EQ(lifecycle("TO 'App.cs' LINE 11 COLUMN 10 SYMBOL 'kept'"), sq::Value{"reached"});
}

TEST(NativeCSharp, AnchorsLifecycleReturnsAndStopsAtBareReturns) {
  auto file = sq::parse_file("Test.cs", R"(class Test {
    static int Give(int z) { return z; }
    static int Wrap(int x) { return Give(x); }
    static void Skip(int v) { return; Give(v); }
    static int Arrow(int x) => Give(x);
}
)", "csharp");
  ASSERT_FALSE(file.has_errors);
  sq::QueryEngine engine({std::move(file)});

  for (const auto *from : {"LINE 2 COLUMN 30", "LINE 3 COLUMN 30", "LINE 4 COLUMN 31",
                           "LINE 5 COLUMN 29"}) {
    SCOPED_TRACE(from);
    const auto result = engine.query(std::string("LIFECYCLE FROM 'Test.cs' ") + from);
    ASSERT_FALSE(result.rows.empty());
    EXPECT_EQ(result.rows.front()[4], sq::Value{"return"});
  }
  const auto call = engine.query("LIFECYCLE FROM 'Test.cs' LINE 3 COLUMN 37");
  ASSERT_FALSE(call.rows.empty());
  EXPECT_EQ(call.rows.front()[4], sq::Value{"call_result"});

  const auto skipped = engine.query("LIFECYCLE FROM 'Test.cs' LINE 4 COLUMN 26 "
                                    "TO 'Test.cs' LINE 2 COLUMN 25 SYMBOL 'z'");
  ASSERT_EQ(skipped.rows.size(), 1U);
  EXPECT_EQ(skipped.rows.front()[13], sq::Value{"not observed"});
  const auto forwarded = engine.query("LIFECYCLE FROM 'Test.cs' LINE 5 COLUMN 26 "
                                      "TO 'Test.cs' LINE 5 COLUMN 29");
  ASSERT_FALSE(forwarded.rows.empty());
  EXPECT_EQ(forwarded.rows.front()[13], sq::Value{"reached"});
}

TEST(NativeCSharp, ResolvesSameTypeAndConstructorsButLeavesOverloadsAndReceiversUncertain) {
  const std::vector<sq::SourceFile> files{sq::parse_file("App.cs", R"(namespace Demo;
class Widget {
  Widget(string name) {}
  void Run(string label, Widget other) {
    this.Show(label);
    Show(label);
    other.Show(label);
    new Widget(label);
    Overloaded(label);
    Virtual(label);
    void ShowLocal(string text) {}
    ShowLocal(label);
  }
  void Show(string value) {}
  void Overloaded(string value) {}
  void Overloaded(object value) {}
  virtual void Virtual(string value) {}
}
)", "csharp")};
  ASSERT_FALSE(files.front().has_errors);
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 7U);
  EXPECT_EQ(result[0].status, "resolved");
  EXPECT_EQ(result[1].status, "resolved");
  EXPECT_EQ(result[2].status, "unsupported");
  EXPECT_EQ(result[3].status, "resolved");
  EXPECT_EQ(result[4].status, "ambiguous");
  EXPECT_EQ(result[5].status, "unsupported");
  EXPECT_EQ(result[6].status, "unsupported");
  ASSERT_NE(result[3].target, nullptr);
  EXPECT_EQ(result[3].target->name, "name");
}
TEST(NativeCSharp, DoesNotFollowShadowedTypesOrTreatOutAsAnInput) {
  const std::vector<sq::SourceFile> files{sq::parse_file("App.cs", R"(namespace Demo;
class Other {
  public void Send(string text) {}
}
class Sender {
  public static void Send(string text) {}
}
class App {
  private Other Sender = new Other();
  void Run(string label) {
    Sender.Send(label);
    Assign(out label);
    Assign(out var temporary);
    Write(label);
  }
  static void Assign(out string value) { value = "new"; }
  static void Write(string message) {}
}
)", "csharp")};
  ASSERT_FALSE(files.front().has_errors);
  const auto result = sq::links(files);
  ASSERT_EQ(result.size(), 4U);
  EXPECT_EQ(result[0].status, "unsupported");
  EXPECT_EQ(result[1].status, "resolved");
  const auto flows = sq::flows(files.front().functions[2]);
  ASSERT_EQ(flows.size(), 1U);
  EXPECT_EQ(flows.front().argument, result[0].argument);
}
} // namespace
