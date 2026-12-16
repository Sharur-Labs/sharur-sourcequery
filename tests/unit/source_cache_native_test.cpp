#include "native/source_cache.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <future>

namespace {
namespace fs = std::filesystem;

class SourceCacheTest : public testing::Test {
protected:
  void SetUp() override {
    const auto *test = testing::UnitTest::GetInstance()->current_test_info();
    directory = fs::canonical(fs::temp_directory_path()) / "sourcequery-tests" /
                test->test_suite_name() / test->name();
    fs::remove_all(directory);
    root = directory / "checkout";
    fs::create_directories(root);
    cache_path = directory / "cache";
  }

  void TearDown() override { fs::remove_all(directory); }

  [[nodiscard]] fs::path entry_path() const {
    for (const auto &entry : fs::recursive_directory_iterator(cache_path)) {
      if (entry.path().extension() == ".sqcache") {
        return entry.path();
      }
    }
    return {};
  }

  fs::path directory, root, cache_path;
};

sq::SourceFile model(std::string_view source) {
  sq::SourceFile file;
  file.path = "src/library.js";
  file.language = "javascript";
  file.has_errors = true;
  file.package = "library";
  file.receiver_types = {"write"};
  file.python_bases = {"Base", "models.Record"};
  file.cpp_call_names = {"canonical"};
  file.cpp_classes = {"ns::Owner"};
  file.cpp_local_classes = {"Local"};
  file.cpp_bases.push_back({"ns::Owner", "::Parent", true});
  file.cpp_declared_members = {"ns::Owner::run", "Local::create"};
  file.cpp_static_members = {"Local::create"};
  file.cpp_blocked_members = {"ns::Owner::run"};
  file.imports.push_back({"write", "disk", "save"});
  auto &function = file.functions.emplace_back();
  function.name = "store";
  function.line = 1;
  function.column = 2;
  function.end_line = 9;
  function.eligible = false;
  function.file_local = true;
  function.static_member = true;
  function.cpp_template = true;
  function.member = true;
  function.scope = "Service";
  function.exports = {"default", "store"};
  function.parameters.push_back({"data", 1, 1, 7, sq::BindingKind::keyword_only});
  const sq::BranchPath branches{{5, 8, 82, 3, 3, 2, "unless"}};
  auto &call = function.calls.emplace_back();
  call = {"write", 4, 5, {}, false, 10, 80, branches};
  call.receiver = 1;
  call.cpp_name = 1;
  call.arguments.push_back({"data=", 1, 4, 12, 0, {"data", "value"}, sq::BindingKind::keyword,
                            0, 4, static_cast<sq::ByteOffset>(source.size())});
  function.assignments.push_back({"saved", {"data"}, 10, 82, 4, 5, sq::CallSite{10, 80},
                                  branches});
  function.returns.push_back({8, 3, 70, {"saved"}, std::nullopt, branches, 76});
  function.parameter_uses.push_back({0, 4, 12, 1, 1});
  function.parameter_use_aliases.push_back({0, 0});
  file.argument_source = std::make_shared<const std::string>(source);
  return file;
}

TEST_F(SourceCacheTest, RestoresParsedFactsAndCroppedArgumentSourceAfterReopening) {
  const std::string source = "data=" + std::string(250, 'x');
  const auto file = model(source);
  sq::SourceCache(cache_path, root).store(file, source);

  auto cached = sq::SourceCache(cache_path, root).load(file.path, file.language, source);
  ASSERT_TRUE(cached);
  EXPECT_EQ(cached->path, file.path);
  EXPECT_EQ(cached->language, file.language);
  EXPECT_EQ(cached->package, "library");
  EXPECT_EQ(cached->receiver_types, file.receiver_types);
  EXPECT_EQ(cached->python_bases, file.python_bases);
  EXPECT_EQ(cached->cpp_call_names, file.cpp_call_names);
  EXPECT_EQ(cached->cpp_classes, file.cpp_classes);
  EXPECT_EQ(cached->cpp_local_classes, file.cpp_local_classes);
  ASSERT_EQ(cached->cpp_bases.size(), 1U);
  EXPECT_EQ(cached->cpp_bases[0].owner, "ns::Owner");
  EXPECT_EQ(cached->cpp_bases[0].base, "::Parent");
  EXPECT_TRUE(cached->cpp_bases[0].final_class);
  EXPECT_EQ(cached->cpp_declared_members, file.cpp_declared_members);
  EXPECT_EQ(cached->cpp_static_members, file.cpp_static_members);
  EXPECT_EQ(cached->cpp_blocked_members, file.cpp_blocked_members);
  EXPECT_TRUE(cached->has_errors);
  ASSERT_EQ(cached->imports.size(), 1U);
  EXPECT_EQ(cached->imports.front().local, "write");
  EXPECT_EQ(cached->imports.front().module, "disk");
  EXPECT_EQ(cached->imports.front().member, "save");
  ASSERT_TRUE(cached->argument_source);
  EXPECT_EQ(*cached->argument_source, source);

  ASSERT_EQ(cached->functions.size(), 1U);
  const auto &function = cached->functions.front();
  EXPECT_EQ(function.name, "store");
  EXPECT_EQ(function.line, 1);
  EXPECT_EQ(function.column, 2);
  EXPECT_EQ(function.end_line, 9);
  EXPECT_FALSE(function.eligible);
  EXPECT_TRUE(function.file_local);
  EXPECT_TRUE(function.static_member);
  EXPECT_TRUE(function.cpp_template);
  EXPECT_TRUE(function.member);
  ASSERT_FALSE(function.calls.empty());
  EXPECT_EQ(function.calls.front().receiver, 1U);
  EXPECT_EQ(function.calls.front().cpp_name, 1U);
  EXPECT_EQ(function.scope, "Service");
  EXPECT_EQ(function.exports, (sq::Names{"default", "store"}));
  ASSERT_EQ(function.parameters.size(), 1U);
  const auto &parameter = function.parameters.front();
  EXPECT_EQ(parameter.name, "data");
  EXPECT_EQ(parameter.position, 1);
  EXPECT_EQ(parameter.line, 1);
  EXPECT_EQ(parameter.column, 7);
  EXPECT_EQ(parameter.kind, sq::BindingKind::keyword_only);

  ASSERT_EQ(function.calls.size(), 1U);
  const auto &call = function.calls.front();
  EXPECT_EQ(call.callee, "write");
  EXPECT_EQ(call.line, 4);
  EXPECT_EQ(call.column, 5);
  EXPECT_FALSE(call.supported);
  EXPECT_EQ(call.offset, 10U);
  EXPECT_EQ(call.end_offset, 80U);
  ASSERT_EQ(call.branches.size(), 1U);
  const auto &arm = call.branches.front();
  EXPECT_EQ(arm.control_offset, 5U);
  EXPECT_EQ(arm.offset, 8U);
  EXPECT_EQ(arm.end_offset, 82U);
  EXPECT_EQ(arm.line, 3);
  EXPECT_EQ(arm.column, 3);
  EXPECT_EQ(arm.exhaustive_arms, 2U);
  EXPECT_EQ(arm.label, "unless");
  ASSERT_EQ(call.arguments.size(), 1U);
  const auto &argument = call.arguments.front();
  EXPECT_EQ(argument.text, "data=");
  EXPECT_EQ(argument.position, 1);
  EXPECT_EQ(argument.line, 4);
  EXPECT_EQ(argument.column, 12);
  EXPECT_EQ(argument.offset, 0U);
  EXPECT_EQ(argument.kind, sq::BindingKind::keyword);
  EXPECT_EQ(sq::argument_keyword(argument), "data");
  EXPECT_EQ(argument.original_text_length, source.size());
  EXPECT_TRUE(argument.identifiers == (sq::Names{"data", "value"}));

  ASSERT_EQ(function.assignments.size(), 1U);
  const auto &assignment = function.assignments.front();
  EXPECT_EQ(assignment.name, "saved");
  EXPECT_TRUE(assignment.identifiers == sq::Names{"data"});
  EXPECT_EQ(assignment.offset, 10U);
  EXPECT_EQ(assignment.scope_end, 82U);
  EXPECT_EQ(assignment.line, 4);
  EXPECT_EQ(assignment.column, 5);
  ASSERT_TRUE(assignment.result_call);
  EXPECT_EQ(assignment.result_call->offset, 10U);
  EXPECT_EQ(assignment.result_call->end_offset, 80U);
  ASSERT_EQ(assignment.branches.size(), 1U);
  EXPECT_EQ(assignment.branches.front().label, "unless");

  ASSERT_EQ(function.returns.size(), 1U);
  const auto &returned = function.returns.front();
  EXPECT_EQ(returned.line, 8);
  EXPECT_EQ(returned.column, 3);
  EXPECT_EQ(returned.offset, 70U);
  EXPECT_EQ(returned.end_offset, 76U);
  EXPECT_TRUE(returned.identifiers == sq::Names{"saved"});
  EXPECT_FALSE(returned.result_call);
  ASSERT_EQ(returned.branches.size(), 1U);
  EXPECT_EQ(returned.branches.front().label, "unless");

  ASSERT_EQ(function.parameter_use_aliases.size(), 1U);
  EXPECT_EQ(function.parameter_use_aliases.front().assignment, 0U);
  EXPECT_EQ(function.parameter_use_aliases.front().previous, 0U);
  ASSERT_EQ(function.parameter_uses.size(), 1U);
  function.parameter_uses.for_each([](const sq::ParameterUse &use) {
    EXPECT_EQ(use.parameter, 0U);
    EXPECT_EQ(use.line, 4);
    EXPECT_EQ(use.column, 12);
    EXPECT_EQ(use.argument, 1U);
    EXPECT_EQ(use.alias, 1U);
  });
}

TEST_F(SourceCacheTest, RequiresMatchingProjectPathLanguageAndExactBytes) {
  const std::string source = "data=x";
  const auto file = model(source);
  const sq::SourceCache cache(cache_path, root);
  cache.store(file, source);
  ASSERT_TRUE(cache.load(file.path, file.language, source));

  auto timestamp = fs::last_write_time(entry_path());
  EXPECT_FALSE(sq::SourceCache(cache_path, root / "other").load(file.path, file.language, source));
  EXPECT_FALSE(cache.load("renamed.js", file.language, source));
  EXPECT_FALSE(cache.load(file.path, "typescript", source));
  EXPECT_FALSE(cache.load(file.path, file.language, "data=y"));
  EXPECT_FALSE(cache.load(file.path, file.language, "data=xx"));
  EXPECT_EQ(fs::last_write_time(entry_path()), timestamp);

  cache.store(file, "data=y");
  EXPECT_FALSE(cache.load(file.path, file.language, source));
  EXPECT_TRUE(cache.load(file.path, file.language, "data=y"));
}

TEST_F(SourceCacheTest, RejectsDanglingCallNameIndices) {
  const std::string source = "data=" + std::string(250, 'x');
  sq::SourceCache cache(cache_path, root);
  for (const bool receiver : {true, false}) {
    auto file = model(source);
    auto &call = file.functions.front().calls.front();
    (receiver ? call.receiver : call.cpp_name) = 2;
    cache.store(file, source);
    EXPECT_FALSE(cache.load(file.path, file.language, source));
  }
}

TEST_F(SourceCacheTest, TreatsCorruptAndUnsupportedVersionsAsMisses) {
  const std::string source = "data=x";
  const auto file = model(source);
  const sq::SourceCache cache(cache_path, root);
  cache.store(file, source);
  const auto entry = entry_path();
  ASSERT_FALSE(entry.empty());

  // Damage a payload byte without changing the length.
  std::fstream(entry, std::ios::binary | std::ios::in | std::ios::out).seekp(-1, std::ios::end).put('!');
  EXPECT_FALSE(cache.load(file.path, file.language, source));
  cache.store(file, source);
  ASSERT_TRUE(cache.load(file.path, file.language, source));

  // Damage the format version while leaving the payload and source intact.
  std::fstream(entry, std::ios::binary | std::ios::in | std::ios::out).seekp(4).put('\0');
  EXPECT_FALSE(cache.load(file.path, file.language, source));
  cache.store(file, source);
  ASSERT_TRUE(cache.load(file.path, file.language, source));

  fs::resize_file(entry, fs::file_size(entry) - 1);
  EXPECT_FALSE(cache.load(file.path, file.language, source));

  // This entry has valid framing and a matching checksum but invalid facts.
  auto malformed = file;
  malformed.functions.front().calls.front().arguments.front().keyword_offset = 1000;
  cache.store(malformed, source);
  EXPECT_FALSE(cache.load(file.path, file.language, source));
}

TEST_F(SourceCacheTest, HandlesConcurrentWritersAndAnUnavailableCache) {
  const sq::SourceCache cache(cache_path, root);
  const auto publish = [&](std::string_view source, std::string_view name) {
    auto file = model(source);
    file.functions.front().name = name;
    for (int i = 0; i < 12; ++i) {
      cache.store(file, source);
      const auto cached = cache.load(file.path, file.language, source);
      if (cached) {
        EXPECT_EQ(cached->functions.front().name, name);
      }
    }
  };
  auto first = std::async(std::launch::async, publish, "data=x", "first");
  auto second = std::async(std::launch::async, publish, "data=y", "second");
  first.get();
  second.get();
  auto file = model("data=x");
  const auto x = cache.load(file.path, file.language, "data=x");
  const auto y = cache.load(file.path, file.language, "data=y");
  ASSERT_NE(x.has_value(), y.has_value());
  EXPECT_EQ(x ? x->functions.front().name : y->functions.front().name, x ? "first" : "second");
  EXPECT_EQ(std::distance(fs::directory_iterator(entry_path().parent_path()),
                          fs::directory_iterator{}),
            1);

  const auto blocked = directory / "blocked";
  std::ofstream(blocked) << "not a directory";
  const sq::SourceCache unavailable(blocked, root);
  unavailable.store(file, "data=x");
  EXPECT_FALSE(unavailable.load(file.path, file.language, "data=x"));
}

TEST_F(SourceCacheTest, KeepsEntriesPrivateAndCleansUpFailedPublication) {
  const std::string source = "data=x";
  const auto file = model(source);
  const sq::SourceCache cache(cache_path, root);
  cache.store(file, source);
  const auto entry = entry_path();
  ASSERT_FALSE(entry.empty());
#ifndef _WIN32
  EXPECT_EQ(fs::status(entry).permissions() & (fs::perms::group_all | fs::perms::others_all),
            fs::perms::none);
#endif

  fs::remove(entry);
  fs::create_directory(entry);
  cache.store(file, source);
  EXPECT_TRUE(fs::is_directory(entry));
  EXPECT_EQ(std::distance(fs::directory_iterator(entry.parent_path()), fs::directory_iterator{}),
            1);

  fs::remove(entry);
  cache.store(file, source);
  EXPECT_TRUE(cache.load(file.path, file.language, source));
}

TEST_F(SourceCacheTest, IgnoresSymbolicLinks) {
  const std::string source = "data=x";
  const auto file = model(source);
  const sq::SourceCache cache(cache_path, root);
  cache.store(file, source);
  const auto entry = entry_path();
  ASSERT_FALSE(entry.empty());
  const auto saved = directory / "saved.sqcache";
  fs::rename(entry, saved);
  std::error_code error;
  fs::create_symlink(saved, entry, error);
  if (error) {
    GTEST_SKIP() << error.message();
  }
  EXPECT_FALSE(cache.load(file.path, file.language, source));

  const auto alternate = directory / "alternate";
  fs::create_directory_symlink(cache_path, alternate);
  const sq::SourceCache linked(alternate, root);
  linked.store(file, "data=y");
  EXPECT_FALSE(linked.load(file.path, file.language, "data=y"));
  EXPECT_TRUE(fs::is_symlink(fs::symlink_status(entry)));
}

} // namespace
