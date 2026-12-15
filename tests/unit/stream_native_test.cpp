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
} // namespace
