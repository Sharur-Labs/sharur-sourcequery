#include "sql.hpp"

#include <future>
#include <gtest/gtest.h>

namespace {
using sq::QueryEngine;
using sq::QueryError;
using sq::SourceFile;

void check_readers(std::size_t count) {
  std::vector<SourceFile> files(count);
  for (std::size_t i = 0; i < count; ++i) {
    files[i].path = "page" + std::to_string(i) + ".js";
    files[i].language = "javascript";
  }
  auto engine = std::make_unique<QueryEngine>(files);
  auto left = engine->reader();
  auto right = engine->reader();
  engine.reset();
  auto worker = [](QueryEngine &query, const std::string &path) {
    for (int i = 0; i != 32; ++i) {
      auto result = query.query("SELECT path FROM files WHERE path = :path", {{"path", path}});
      if (result.rows.size() != 1 || std::get<std::string>(result.rows.front().at(0)) != path) {
        return false;
      }
    }
    return true;
  };
  auto first = std::async(std::launch::async, worker, std::ref(*left), "page0.js");
  auto second = std::async(std::launch::async, worker, std::ref(*right), "page1.js");
  EXPECT_TRUE(first.get());
  EXPECT_TRUE(second.get());
  EXPECT_THROW(left->query("UPDATE files SET path='edited'"), QueryError);
  EXPECT_THROW(right->query("ATTACH ':memory:' AS other"), QueryError);
  EXPECT_THROW(left->query("PRAGMA query_only=OFF"), QueryError);
  EXPECT_THROW(left->query("WITH RECURSIVE c(y) AS (VALUES(1) UNION ALL SELECT y+1 FROM c) "
                           "SELECT SUM(y) FROM c"), QueryError);
  auto next = right->reader();
  left.reset();
  right.reset();
  const auto result = next->query("SELECT count(*) FROM files");
  ASSERT_EQ(result.rows.size(), 1U);
  EXPECT_EQ(std::get<std::int64_t>(result.rows.front().at(0)), static_cast<std::int64_t>(count));
}

TEST(NativeReaders, SmallIndexRetainsBindingsProtectionAndLifetime) { check_readers(2); }

TEST(NativeReaders, LargeIndexRetainsBindingsProtectionAndLifetime) { check_readers(10'000); }

TEST(NativeReaders, RejectsPartiallyBuiltLargeIndex) {
  std::vector<SourceFile> files(10'000);
  EXPECT_THROW({ QueryEngine failed(files); }, QueryError);
}
} // namespace
