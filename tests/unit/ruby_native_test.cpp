#include "cli.hpp"
#include "flow.hpp"
#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace {
using sq::BindingKind;
using sq::Value;
using Rows = std::vector<std::vector<Value>>;

TEST(Ruby, DiscoversRailsSourceFiles) {
  namespace fs = std::filesystem;
  const auto root = fs::temp_directory_path() / "sourcequery-tests" / "rails-discovery";
  fs::create_directories(root / "app" / "controllers");
  fs::create_directories(root / "app" / "views");
  std::ofstream(root / "app" / "controllers" / "greetings_controller.RB")
      << "class GreetingsController < ApplicationController\n  def show; end\nend\n";
  std::ofstream(root / "app" / "views" / "show.html.erb") << "<%= greeting %>";
  std::ostringstream warnings;
  const auto files = sq::discover(root, warnings);
  fs::remove_all(root);

  ASSERT_TRUE(warnings.str().empty());
  ASSERT_EQ(files.size(), 1U);
  EXPECT_EQ(files[0].path, "app/controllers/greetings_controller.RB");
  EXPECT_EQ(files[0].language, "ruby");
  EXPECT_FALSE(files[0].has_errors);
  sq::QueryEngine engine(files);
  EXPECT_EQ(engine.query("OVERVIEW SUMMARY").rows,
            (Rows{{"ruby", std::int64_t{1}, std::int64_t{1}, std::int64_t{0}, std::int64_t{0}}}));
}

TEST(Ruby, ExtractsMethodsParametersAndCalls) {
  const auto file = sq::parse_file("service.rb", R"ruby(class Service
  class << self
    def perform(value, count = 1, *rest, tag:, **options, &block)
      report value, count, tag: tag
      self.finish!
      value
      block.call(value)
    end
    def finish! = true
  end
end
)ruby",
                                   "ruby");

  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 2U);
  const auto &perform = file.functions.front();
  EXPECT_EQ(perform.name, "perform");
  EXPECT_EQ(perform.scope, "Service.");
  EXPECT_EQ(perform.line, 3);
  EXPECT_EQ(perform.column, 5);
  EXPECT_EQ(perform.end_line, 8);
  ASSERT_EQ(perform.parameters.size(), 6U);
  EXPECT_EQ(perform.parameters[0].name, "value");
  EXPECT_EQ(perform.parameters[0].position, 1);
  EXPECT_EQ(perform.parameters[0].column, 17);
  EXPECT_EQ(perform.parameters[1].name, "count");
  EXPECT_EQ(perform.parameters[1].kind, BindingKind::positional_only);
  EXPECT_EQ(perform.parameters[2].kind, BindingKind::variadic_positional);
  EXPECT_EQ(perform.parameters[3].kind, BindingKind::keyword_only);
  EXPECT_EQ(perform.parameters[4].kind, BindingKind::variadic_keyword);
  EXPECT_EQ(perform.parameters[5].name, "block");

  ASSERT_EQ(perform.calls.size(), 3U);
  EXPECT_EQ(perform.calls[0].callee, "report");
  EXPECT_EQ(perform.calls[0].line, 4);
  EXPECT_EQ(perform.calls[0].column, 7);
  ASSERT_EQ(perform.calls[0].arguments.size(), 3U);
  const auto &keyword = perform.calls[0].arguments[2];
  EXPECT_EQ(keyword.text, "tag: tag");
  EXPECT_EQ(sq::argument_keyword(keyword), "tag");
  EXPECT_EQ(keyword.identifiers, (sq::Names{"tag"}));
  EXPECT_EQ(perform.calls[1].callee, "self.finish!");
  EXPECT_TRUE(perform.calls[1].arguments.empty());
  EXPECT_EQ(perform.calls[2].callee, "block.call");
  EXPECT_FALSE(perform.calls[2].supported);
}

TEST(Ruby, NavigatesAndTracesAcrossRailsFiles) {
  constexpr auto controller = "app/controllers/greetings_controller.rb";
  sq::QueryEngine engine(
      {sq::parse_file(controller, R"ruby(class GreetingsController < ApplicationController
  def show(name, greeting:)
    recipient = name
    ::Messages::GreetingService.compose greeting, recipient: recipient
    self.finish
  end
  def finish; end
end
)ruby",
                      "ruby"),
       sq::parse_file("app/services/greeting_service.rb", R"ruby(module Messages
  class GreetingService
    def self.compose(greeting, recipient:)
      decorate(greeting, recipient:)
    end
    def self.decorate(prefix, recipient:)
      "#{prefix} #{recipient}"
    end
  end
end
)ruby",
                      "ruby")});

  auto result = engine.query("CALLS TO '::Messages::GreetingService.compose'");
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(result.rows[0], (std::vector<Value>{controller, std::int64_t{4}, std::int64_t{5},
                                                "show", "::Messages::GreetingService.compose"}));
  EXPECT_EQ(engine.query("CALLS FROM 'show'").rows.size(), 2U);
  EXPECT_EQ(engine.query("DEFINITIONS 'compose'").rows.size(), 1U);
  EXPECT_EQ(engine.query("LOCATE 'app/controllers/greetings_controller.rb' LINE 4").rows.size(),
            2U);
  result = engine.query("TRACE PARAMETER 'name' IN 'show' TO 'decorate'");
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(result.rows[0][0], Value{std::int64_t{2}});
  EXPECT_EQ(result.trace_rows[0].parent_chain, "::Messages::GreetingService.compose");
  result = engine.query("TRACE PARAMETER 'greeting' IN 'show' TO 'decorate'");
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(result.rows[0][0], Value{std::int64_t{2}});
  EXPECT_EQ(engine.query("SELECT status FROM argument_links ORDER BY argument_id").rows,
            (Rows{{"resolved"}, {"resolved"}, {"resolved"}, {"resolved"}}));
}

TEST(Ruby, KeepsDynamicAndAmbiguousTargetsUnlinked) {
  const std::vector<sq::SourceFile> files{
      sq::parse_file("controller.rb", R"ruby(class Controller
  def action(value, target)
    target.present? value
    Service.present? value
    send :present?, value
    forward value, *target
    forward(value, label: value, **target)
    forward(value, :fixed) { |value| forward value }
  end
  def forward(head, second = nil, label: nil); end
end
)ruby",
                     "ruby"),
      sq::parse_file("first.rb", "class Service; def self.present?(arg); end; end", "ruby"),
      sq::parse_file("second.rb", "class Service; def self.present?(arg); end; end", "ruby")};
  const auto links = sq::links(files);
  ASSERT_EQ(links.size(), 12U);
  EXPECT_EQ(links[0].status, "unsupported");
  EXPECT_EQ(links[1].status, "ambiguous");
  EXPECT_EQ(links[2].status, "unresolved");
  EXPECT_EQ(links[3].status, "unresolved");
  EXPECT_EQ(links[4].status, "resolved");
  EXPECT_EQ(links[5].status, "unmapped");
  EXPECT_EQ(links[6].status, "resolved");
  EXPECT_EQ(links[7].status, "unmapped");
  EXPECT_EQ(links[8].status, "unmapped");
  EXPECT_EQ(links[9].status, "resolved");
  EXPECT_EQ(links[10].status, "resolved");
  EXPECT_EQ(links[11].status, "unsupported");
  EXPECT_TRUE(files[0].functions[0].calls.back().arguments[0].identifiers.empty());
}

TEST(Ruby, RetainsConnectionsToSimpleReturns) {
  const auto file = sq::parse_file("returns.rb", R"ruby(def entry(input)
  name = input
  echo(name)
end
def echo(val)
  return val
end
)ruby",
                                   "ruby");
  ASSERT_FALSE(file.has_errors);
  ASSERT_EQ(file.functions.size(), 2U);
  const auto &entry = file.functions[0];
  ASSERT_EQ(entry.returns.size(), 1U);
  EXPECT_TRUE(entry.returns[0].result_call.has_value());
  ASSERT_EQ(file.functions[1].returns.size(), 1U);
  EXPECT_EQ(file.functions[1].returns[0].identifiers, (sq::Names{"val"}));
}
} // namespace
