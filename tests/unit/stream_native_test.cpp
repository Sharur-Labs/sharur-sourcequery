#include "flow.hpp"
#include "parser.hpp"
#include "sql.hpp"

#include <gtest/gtest.h>

namespace {
TEST(StreamLinks, MaintainsTheInsertedArgumentOrderAcrossCallsAndFiles) {
  const std::vector<sq::SourceFile> files{
      sq::parse_file("a.js", R"(
        import {greet} from './b.js';
        function one(x) { greet(x, 'a'); missing(x); }
        function two(y) { noop(); greet(y); }
      )", "javascript"),
      sq::parse_file("b.js", R"(
        export function greet(name, note) { show(note); }
        function show(value) { return value; }
      )", "javascript")};
  std::vector<const sq::Argument *> expected;
  for (const auto &file : files) {
    for (const auto &function : file.functions) {
      for (const auto &call : function.calls) {
        for (const auto &argument : call.arguments) {
          expected.push_back(&argument);
        }
      }
    }
  }
  ASSERT_EQ(expected.size(), 5U);
  std::size_t seen = 0;
  sq::visit_links(files, [&](const sq::Link &link) {
    ASSERT_LT(seen, expected.size());
    EXPECT_EQ(link.argument, expected[seen++]);
  });
  EXPECT_EQ(seen, expected.size());

  sq::QueryEngine engine(files);
  const auto result = engine.query(R"(
    SELECT a.text, l.status, p.name FROM arguments a
    JOIN argument_links l ON l.argument_id = a.id
    LEFT JOIN parameters p ON p.id = l.target_parameter_id ORDER BY a.id
  )");
  using Rows = std::vector<std::vector<sq::Value>>;
  const Rows expected_rows{{"x", "resolved", "name"}, {"'a'", "resolved", "note"},
                           {"x", "unresolved", std::monostate{}}, {"y", "resolved", "name"},
                           {"note", "resolved", "value"}};
  EXPECT_EQ(result.rows, expected_rows);
}

TEST(StreamLinks, IndexesCallTargetsIndependentlyOfArgumentLinksWhenEnabled) {
  const std::vector<sq::SourceFile> files{
      sq::parse_file("caller.js", R"(
        import {ping as send} from './target.js';
        function start() { send(); send(1); external.send(); missing(); }
      )", "javascript"),
      sq::parse_file("target.js", "export function ping() {}", "javascript")};
  sq::QueryEngine default_engine(files);
  const auto private_table = "SELECT name FROM sqlite_master WHERE name = '_call_targets'";
  EXPECT_TRUE(default_engine.query(private_table).rows.empty());
  EXPECT_EQ(sq::QueryEngine::schema().find("_call_targets"), std::string::npos);

  sq::QueryEngine desktop_engine(files, {}, sq::CallGraphIndex::enabled);
  const auto reader = desktop_engine.reader();
  using Rows = std::vector<std::vector<sq::Value>>;
  const Rows expected_targets{
      {"send", "target.js", "ping", "resolved"},
      {"send", "target.js", "ping", "resolved"},
      {"external.send", std::monostate{}, std::monostate{}, "unsupported"},
      {"missing", std::monostate{}, std::monostate{}, "unresolved"}};
  EXPECT_EQ(reader->query(R"(
    SELECT call.callee, file.path, fn.name, target.status
    FROM _call_targets AS target
    JOIN calls AS call ON call.id = target.call_id
    LEFT JOIN functions AS fn ON fn.id = target.target_function_id
    LEFT JOIN files AS file ON file.id = fn.file_id
    ORDER BY call.id
  )").rows, expected_targets);

  const auto argument_links = "SELECT status, target_parameter_id FROM argument_links";
  const Rows expected_arguments{{"unmapped", std::monostate{}}};
  EXPECT_EQ(reader->query(argument_links).rows, expected_arguments);
  EXPECT_EQ(default_engine.query(argument_links).rows, expected_arguments);
}
} // namespace
