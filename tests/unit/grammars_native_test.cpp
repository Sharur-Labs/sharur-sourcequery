#include <gtest/gtest.h>
#include <sqlite3.h>
#include <tree_sitter/api.h>

#include <memory>

extern "C" {
const TSLanguage *tree_sitter_c();
const TSLanguage *tree_sitter_cpp();
const TSLanguage *tree_sitter_go();
const TSLanguage *tree_sitter_rust();
const TSLanguage *tree_sitter_python();
const TSLanguage *tree_sitter_javascript();
const TSLanguage *tree_sitter_typescript();
const TSLanguage *tree_sitter_tsx();
}

TEST(NativeDependencies, AllGrammarsMatchRuntime) {
  const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(
      ts_parser_new(), &ts_parser_delete);
  ASSERT_NE(parser, nullptr);
  for (const auto language :
       {tree_sitter_c, tree_sitter_cpp, tree_sitter_go, tree_sitter_rust,
        tree_sitter_python, tree_sitter_javascript, tree_sitter_typescript,
        tree_sitter_tsx}) {
    EXPECT_TRUE(ts_parser_set_language(parser.get(), language()));
  }
}

TEST(NativeDependencies, SQLiteSupportsRecursiveQueries) {
  sqlite3 *db = nullptr;
  const int status = sqlite3_open(":memory:", &db);
  const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection(db, &sqlite3_close);
  ASSERT_EQ(status, SQLITE_OK);
  EXPECT_EQ(sqlite3_exec(db, "WITH RECURSIVE t(x) AS (SELECT 1 UNION ALL "
                             "SELECT x+1 FROM t WHERE x<3) SELECT * FROM t",
                         nullptr, nullptr, nullptr),
            SQLITE_OK);
}
