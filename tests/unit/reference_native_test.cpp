#include "reference.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace {

auto contains(const sq::Result &result, std::string_view section, std::string_view text) -> bool {
  return std::any_of(result.rows.begin(), result.rows.end(), [&](const auto &row) {
    return std::get<std::string>(row.at(0)) == section &&
           std::get<std::string>(row.at(1)).find(text) != std::string::npos;
  });
}

TEST(ApiReference, ReturnsSpecificMigrationAndValidationGuidance) {
  const auto strcpy = sq::api_reference("strcpy");
  EXPECT_EQ(strcpy.columns, (sq::Names{"section", "guidance"}));
  EXPECT_FALSE(strcpy.truncated);
  EXPECT_FALSE(strcpy.cross_trace);
  EXPECT_TRUE(contains(strcpy, "Risk", "destination capacity"));
  EXPECT_TRUE(contains(strcpy, "Migration", "int n = snprintf(dst, cap, \"%s\", src)"));
  EXPECT_TRUE(contains(strcpy, "Migration", "actual dst capacity"));
  EXPECT_TRUE(contains(strcpy, "Migration", "non-overlapping NUL-terminated src"));
  EXPECT_TRUE(contains(strcpy, "Migration", "n >= 0 && (size_t)n < cap"));
  EXPECT_TRUE(contains(strcpy, "Validate", "exact fit"));
  EXPECT_TRUE(contains(strcpy, "Docs", "https://en.cppreference.com/w/c/string/byte/strcpy"));
  EXPECT_TRUE(contains(strcpy, "Docs", "https://en.cppreference.com/w/c/io/fprintf"));

  for (const auto name : {"sprintf", "snprintf"}) {
    const auto formatting = sq::api_reference(name);
    EXPECT_TRUE(contains(formatting, "Migration", "actual dst capacity"));
    EXPECT_TRUE(contains(formatting, "Migration", "n to snprintf's return value"));
    EXPECT_TRUE(contains(formatting, "Migration", "n >= 0 && (size_t)n < cap"));
  }
  EXPECT_TRUE(contains(sq::api_reference("snprintf"), "Risk", "truncate"));

  const auto gets = sq::api_reference("gets");
  EXPECT_TRUE(contains(gets, "Migration", "fgets"));
  EXPECT_TRUE(contains(gets, "Migration", "retained newline"));
  EXPECT_TRUE(contains(gets, "Migration", "partial lines"));
}

TEST(ApiReference, BoundsBothStrcatStringsBeforeAppending) {
  const auto strcat = sq::api_reference("strcat");
  EXPECT_TRUE(contains(strcat, "Migration", "memchr within actual byte capacities"));
  EXPECT_TRUE(contains(strcat, "Migration", "cap (dst) and src_cap (src)"));
  EXPECT_TRUE(contains(strcat, "Migration", "Reject missing NULs"));
  EXPECT_TRUE(contains(strcat, "Migration", "used = dst NUL offset"));
  EXPECT_TRUE(contains(strcat, "Migration", "src_len = src NUL offset"));
  EXPECT_TRUE(contains(strcat, "Migration", "src_len < cap - used"));
  EXPECT_TRUE(contains(strcat, "Migration", "memmove(dst + used, src, src_len + 1)"));
  EXPECT_TRUE(contains(strcat, "Validate", "missing NUL in either buffer, exact fit"));
}

TEST(ApiReference, DistinguishesReactPropsFromDomProperties) {
  const auto react = sq::api_reference("dangerouslySetInnerHTML");
  EXPECT_EQ(react.rows, sq::api_reference("dangerousinnerhtml").rows);
  EXPECT_TRUE(contains(react, "API", "dangerouslySetInnerHTML (React)"));
  EXPECT_TRUE(contains(react, "Migration", "<div>{text}</div>"));

  const auto dom = sq::api_reference("innerHTML");
  EXPECT_NE(react.rows, dom.rows);
  EXPECT_TRUE(contains(dom, "API", "innerHTML (DOM)"));
  EXPECT_TRUE(contains(dom, "Migration", "node.textContent"));
}

TEST(ApiReference, FitsVerticalCliOutputForEveryEntry) {
  constexpr std::array<std::string_view, 15> names{"strcpy",
                                                   "strcat",
                                                   "sprintf",
                                                   "snprintf",
                                                   "gets",
                                                   "std::vector::operator[]",
                                                   "pickle.loads",
                                                   "yaml.load",
                                                   "eval",
                                                   "innerHTML",
                                                   "dangerouslySetInnerHTML",
                                                   "child_process.exec",
                                                   "Vec::set_len",
                                                   "std::ptr::copy_nonoverlapping",
                                                   "template.HTML"};
  for (const auto name : names) {
    SCOPED_TRACE(name);
    const auto result = sq::api_reference(name);
    EXPECT_TRUE(contains(result, "Risk", ""));
    EXPECT_TRUE(contains(result, "Migration", ""));
    EXPECT_TRUE(contains(result, "Validate", ""));
    EXPECT_TRUE(contains(result, "Docs", "https://"));
    for (const auto &row : result.rows) {
      ASSERT_EQ(row.size(), 2U);
      EXPECT_LE(std::get<std::string>(row[0]).size(), 9U);
      EXPECT_LE(std::get<std::string>(row[1]).size(), 69U);
    }
  }
}

TEST(ApiReference, RequiresAnExactCaseSensitiveName) {
  for (const auto input : {"STRCPY", " strcpy", "strcpy ", "str*", "", "strcpy gets"}) {
    SCOPED_TRACE(input);
    const auto result = sq::api_reference(input);
    ASSERT_EQ(result.rows.size(), 2U);
    EXPECT_TRUE(contains(result, "Coverage", "No reference entry for that exact API name."));
    EXPECT_TRUE(contains(result, "Coverage", "not a safety guarantee"));
    EXPECT_FALSE(contains(result, "API", ""));
  }
}

} // namespace
