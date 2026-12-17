#include "native/cli.hpp"
#include "native/source_cache.hpp"
#include "native/sql.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace {
namespace fs = std::filesystem;

class IncrementalDiscovery : public testing::Test {
protected:
  void SetUp() override {
    directory_ = fs::canonical(fs::temp_directory_path()) / "sourcequery-tests" / "incremental" /
                 testing::UnitTest::GetInstance()->current_test_info()->name();
    fs::remove_all(directory_);
    root_ = directory_ / "repository";
    fs::create_directories(root_);
    cache_directory_ = directory_ / "cache";
  }

  void TearDown() override { fs::remove_all(directory_); }

  void write(const fs::path &relative, const std::string &source) const {
    std::ofstream(root_ / relative, std::ios::binary) << source;
  }

  std::string write_caller(std::string_view module) const {
    const auto source = "import { render } from './" + std::string(module) + ".js';\n" +
                        "function publish(title) {\n"
                        "  const label = title;\n"
                        "  return render(decorate(label, '" + std::string(800, 'x') + "'));\n"
                        "}\n"
                        "function decorate(value, suffix) { return value; }\n";
    write("app.js", source);
    return source;
  }

  void expect_equivalent(sq::SourceCache &cache, std::string_view rule_name,
                         const sq::Value &target, const sq::SourceObserver &observe = {}) const {
    std::vector<sq::Rule> refreshed_rules, clean_rules;
    std::ostringstream refreshed_warnings, clean_warnings;
    sq::QueryEngine refreshed(
        sq::discover(root_, refreshed_warnings, &refreshed_rules, observe, {&cache, {}}));
    sq::QueryEngine clean(sq::discover(root_, clean_warnings, &clean_rules));
    EXPECT_EQ(refreshed_warnings.str(), clean_warnings.str());
    EXPECT_EQ(refreshed_warnings.str(), "warning: skipping broken.js: source is not UTF-8\n");
    ASSERT_EQ(refreshed_rules.size(), 1U);
    ASSERT_EQ(clean_rules.size(), 1U);
    EXPECT_EQ(refreshed_rules.front().name, rule_name);
    EXPECT_EQ(refreshed_rules.front().name, clean_rules.front().name);
    EXPECT_EQ(refreshed_rules.front().message, clean_rules.front().message);

    for (const auto *table : {"files", "language_totals", "functions", "parameters", "calls",
                              "arguments", "argument_links", "parameter_uses", "flows"}) {
      SCOPED_TRACE(table);
      const auto query = "SELECT * FROM " + std::string(table) + " ORDER BY 1, 2, 3";
      EXPECT_EQ(refreshed.query(query).rows, clean.query(query).rows);
    }
    const auto *lifecycle = "LIFECYCLE FROM 'app.js' LINE 2 COLUMN 18 SYMBOL 'title'";
    const auto clean_lifecycle = clean.query(lifecycle);
    EXPECT_FALSE(clean_lifecycle.rows.empty());
    EXPECT_EQ(refreshed.query(lifecycle).rows, clean_lifecycle.rows);
    const auto *trace = "TRACE PARAMETER 'title' IN 'publish'";
    EXPECT_EQ(refreshed.query(trace).rows, clean.query(trace).rows);

    const auto linked = refreshed.query(R"sql(
SELECT parameters.name
FROM calls
JOIN arguments ON arguments.call_id = calls.id
JOIN argument_links ON argument_links.argument_id = arguments.id
LEFT JOIN parameters ON parameters.id = argument_links.target_parameter_id
WHERE calls.callee = 'render'
)sql");
    ASSERT_EQ(linked.rows.size(), 1U);
    EXPECT_EQ(linked.rows.front().front(), target);
  }

  fs::path directory_, root_, cache_directory_;
};

TEST_F(IncrementalDiscovery, SyntaxTablesAndModuleCallsSurviveCacheReads) {
  write("view.tsx", "function v(k) {const o = new Map(); return <a href={location.href} {...o[k]}/>;}");
  write("service.py", "import importlib\nm = importlib.import_module('core')\n"
                      "@observe\ndef f(x=Depends(load)):\n    return getattr(m,x)\n");
  write("a.rs", "static V: u32 = unsafe { transmute(1) }; fn add(x: i32) -> i32 { x + 1 }");
  write("a.go", "package a\nimport p \"path\"\nfunc f(s string){go func(){p.Clean(s)}(); p.Clean(s[:])}");
  write("a.cpp", "#ifdef ENABLE\nint *f(int *p) { int *q = p + 1; use(q); return q; }\n#endif\n");
  write("App.cs", "[Service] class App { void F(string s){s.Equals(s, StringComparison.Ordinal);} }");
  write("control.rb", "class C\n before_action :show, only: [:home]\nend\nobj.send(:go, **opts)\n");
  sq::SourceCache cache(cache_directory_, fs::canonical(root_));
  std::ostringstream diagnostics;
  sq::QueryEngine cold(sq::discover(root_, diagnostics, nullptr, {}, {&cache, {}}));
  sq::QueryEngine warm(sq::discover(root_, diagnostics, nullptr, {}, {&cache, {}}));
  EXPECT_TRUE(diagnostics.str().empty()) << diagnostics.str();
  for (const auto *table : {"functions", "calls", "arguments", "parameters", "assignments",
                            "python_defaults", "python_decorators", "annotations", "bracket_sites",
                            "property_reads", "jsx_bindings", "go_slices", "go_spawns",
                            "controller_macros", "rust_arithmetic", "rust_blocks", "expressions"}) {
    SCOPED_TRACE(table);
    const auto sql = "SELECT * FROM " + std::string(table) + " ORDER BY id";
    const auto rows = cold.query(sql).rows;
    EXPECT_FALSE(rows.empty());
    EXPECT_EQ(rows, warm.query(sql).rows);
  }
  const auto sites = warm.query(
      "SELECT callee FROM calls JOIN functions ON function_id=functions.id "
      "WHERE (name='<module>' AND dispatch_kind<>'') OR "
      "(name='<initializer>' AND calls.in_unsafe AND boundary_sink) ORDER BY callee");
  EXPECT_EQ(sites.rows, (std::vector<std::vector<sq::Value>>{
                            {"importlib.import_module"}, {"obj.send"}, {"transmute"}}));
}

TEST_F(IncrementalDiscovery, RefreshMatchesACleanIndexAfterEditsAddsRenamesAndRemovals) {
  const auto source = write_caller("render");
  write("render.js", "export function render(message) { return message; }\n");
  write("broken.js", std::string(1, static_cast<char>(0xff)));
  write("routes.sq", "RULE 'before' WHEN DEFINITION = 'publish' EMIT 'Original';\n");
  sq::SourceCache cache(cache_directory_, fs::canonical(root_));
  expect_equivalent(cache, "before", std::string("message"));
  const auto saved = cache.load("app.js", "javascript", source);
  ASSERT_TRUE(saved);
  ASSERT_TRUE(saved->argument_source);
  EXPECT_EQ(*saved->argument_source, source);

  std::map<fs::path, fs::file_time_type> timestamps;
  for (const auto &entry : fs::recursive_directory_iterator(cache_directory_)) {
    if (entry.is_regular_file()) {
      fs::last_write_time(entry.path(), fs::file_time_type::clock::now() - std::chrono::hours(24));
      timestamps.emplace(entry.path(), fs::last_write_time(entry.path()));
    }
  }
  ASSERT_EQ(timestamps.size(), 2U);
  std::map<std::string, std::string> observed;
  expect_equivalent(cache, "before", std::string("message"),
                    [&](std::string_view relative, std::string_view bytes) {
                      observed.emplace(relative, bytes);
                    });
  ASSERT_EQ(observed.size(), 2U);
  EXPECT_EQ(observed.at("app.js"), source);
  for (const auto &[path, timestamp] : timestamps) {
    EXPECT_EQ(fs::last_write_time(path), timestamp) << path;
  }

  const auto timestamp = fs::last_write_time(root_ / "render.js");
  write("render.js", "export function render(content) { return content; }\n");
  fs::last_write_time(root_ / "render.js", timestamp);
  write("routes.sq", "RULE 'after' WHEN DEFINITION = 'publish' EMIT 'Updated';\n");
  expect_equivalent(cache, "after", std::string("content"));

  write("a.js", "function added() {}\n");
  expect_equivalent(cache, "after", std::string("content"));

  fs::rename(root_ / "render.js", root_ / "view.js");
  expect_equivalent(cache, "after", std::monostate{});
  write_caller("view");
  expect_equivalent(cache, "after", std::string("content"));

  fs::remove(root_ / "view.js");
  expect_equivalent(cache, "after", std::monostate{});
}

TEST_F(IncrementalDiscovery, CancellationDoesNotPublishDiscoveredRules) {
  write("app.js", "function publish(title) {}\n");
  write("routes.sq", "RULE 'new' WHEN DEFINITION = 'publish' EMIT 'Updated';\n");
  auto rules = sq::parse_rules("RULE 'old' WHEN DEFINITION = 'publish' EMIT 'Original';",
                               "old.sq");
  std::ostringstream warnings;
  bool cancelled = false;
  EXPECT_THROW(sq::discover(root_, warnings, &rules,
                            [&](auto, auto) { cancelled = true; },
                            {nullptr, [&] { return cancelled; }}),
               sq::DiscoveryCancelled);
  ASSERT_EQ(rules.size(), 1U);
  EXPECT_EQ(rules.front().name, "old");
}

TEST_F(IncrementalDiscovery, CancellationCanInterruptSourceAndRuleReads) {
  const auto comment = "/*" + std::string(1024 * 1024, 'x') + "*/\n";
  for (const auto *path : {"large.js", "large.sq"}) {
    SCOPED_TRACE(path);
    write(path, comment);
    int checks = 0;
    std::vector<sq::Rule> rules;
    std::ostringstream warnings;
    bool observed = false;
    // A single file cannot reach this check count through the outer discovery loops.
    EXPECT_THROW(sq::discover(root_, warnings, &rules,
                              [&](auto, auto) { observed = true; },
                              {nullptr, [&] { return ++checks >= 20; }}),
                 sq::DiscoveryCancelled);
    EXPECT_FALSE(observed);
    EXPECT_TRUE(warnings.str().empty());
    fs::remove(root_ / path);
  }
}

TEST_F(IncrementalDiscovery, CancellationCanInterruptConstructionOfTheQueryIndex) {
  std::string source = "function publish(";
  for (int i = 0; i < 400; ++i) {
    if (i > 0) {
      source += ',';
    }
    source += "p" + std::to_string(i);
  }
  write("app.js", source + ") {}\n");
  std::ostringstream warnings;
  auto files = sq::discover(root_, warnings);
  ASSERT_EQ(files.size(), 1U);
  ASSERT_EQ(files.front().functions.front().parameters.size(), 400U);

  int checks = 0;
  EXPECT_THROW((sq::QueryEngine(files, [&] { return ++checks >= 100; })), sq::DiscoveryCancelled);
  sq::QueryEngine completed(std::move(files), [] { return false; });
  EXPECT_EQ(completed.query("SELECT count(*) FROM parameters").rows,
            (std::vector<std::vector<sq::Value>>{{std::int64_t{400}}}));
}
} // namespace
