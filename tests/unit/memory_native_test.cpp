#include "parser.hpp"
#include "sql.hpp"

#include <algorithm>
#include <gtest/gtest.h>

namespace {
TEST(NativeMemory, KeepsFullSqlArgumentAndExactNestedLifecycleSpan) {
  const std::string prefix = "decorate(title, '";
  const std::string argument = prefix + std::string(159 - prefix.size(), 'x') + u8"é" +
                               std::string(320, 'y') + "')";
  const std::string source = "function publish(title) { display(" + argument + "); }\n"
                             "function decorate(value, suffix) { return value; }\n";
  sq::QueryEngine engine({sq::parse_file("layout.js", source, "javascript")});
  const auto stored = engine.query(R"sql(
SELECT arguments.text FROM arguments JOIN calls ON calls.id = arguments.call_id
WHERE calls.callee = 'display'
)sql");
  ASSERT_EQ(stored.rows.size(), 1U);
  EXPECT_EQ(std::get<std::string>(stored.rows[0][0]), argument);

  const auto walk = engine.query("LIFECYCLE FROM 'layout.js' LINE 1 COLUMN 18");
  const auto preview = argument.substr(0, 159) + u8"…";
  const auto match = std::find_if(walk.rows.begin(), walk.rows.end(), [&](const auto &row) {
    return std::get<std::string>(row[4]) == "argument" &&
           std::get<std::string>(row[14]) == preview;
  });
  EXPECT_NE(match, walk.rows.end());
}

TEST(NativeMemory, LinksArgumentsWithKeywordsLongerThanTheLifecyclePreview) {
  const auto keyword = "caption_" + std::string(180, 'x');
  const auto caller = "from layout import display\n"
                      "def publish(title):\n"
                      "    return display(unused=0, " +
                      keyword + "=title + '" + std::string(500, 'y') + "')\n";
  const auto callee =
      "def display(*, unused, " + keyword + "):\n    return " + keyword + "\n";
  sq::QueryEngine engine({sq::parse_file("app.py", caller, "python"),
                          sq::parse_file("layout.py", callee, "python")});
  const auto result = engine.query(R"sql(
SELECT parameters.name, argument_links.status
FROM arguments
JOIN argument_links ON argument_links.argument_id = arguments.id
JOIN parameters ON parameters.id = argument_links.target_parameter_id
WHERE arguments.position = 2
)sql");
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(std::get<std::string>(result.rows[0][0]), keyword);
  EXPECT_EQ(std::get<std::string>(result.rows[0][1]), "resolved");
}
} // namespace
