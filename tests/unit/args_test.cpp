#include "args.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <initializer_list>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

// Owns the argument strings so the string_views inside the returned Command stay
// valid for the whole test. argv[0] is the program name, as in a real invocation.
class Argv {
public:
  Argv(std::initializer_list<std::string> args) : storage_{"sourcequery"} {
    storage_.insert(storage_.end(), args);
    for (auto &arg : storage_)
      ptrs_.push_back(arg.data());
    ptrs_.push_back(nullptr);
  }

  int argc() const { return static_cast<int>(storage_.size()); }
  char **argv() { return ptrs_.data(); }

private:
  std::vector<std::string> storage_;
  std::vector<char *> ptrs_;
};

bool contains(const char *haystack, std::string_view needle) {
  return std::string_view(haystack).find(needle) != std::string_view::npos;
}

// parse_args dereferences std::optionals that may be empty, which aborts under
// _GLIBCXX_ASSERTIONS. Running it in a child process first means such a crash fails
// only the current test instead of killing the whole test binary.
#define ASSERT_PARSE_DOES_NOT_CRASH(args)                                              \
  ASSERT_EXIT(                                                                         \
      {                                                                                \
        parse_args((args).argc(), (args).argv());                                      \
        std::exit(0);                                                                  \
      },                                                                               \
      ::testing::ExitedWithCode(0), "")

// ---------------------------------------------------------------------------
// ServerMode
// ---------------------------------------------------------------------------

TEST(ParseArgsServerMode, NoArgumentsSelectsServerModeWithDefaults) {
  Argv args{};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *srv = std::get_if<ServerMode>(&cmd);
  ASSERT_NE(srv, nullptr);
  EXPECT_EQ(srv->host, "127.0.0.1");
  EXPECT_EQ(srv->port, 8000);
}

TEST(ParseArgsServerMode, ShortHostFlagSetsHost) {
  Argv args{"-h", "0.0.0.0"};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *srv = std::get_if<ServerMode>(&cmd);
  ASSERT_NE(srv, nullptr);
  EXPECT_EQ(srv->host, "0.0.0.0");
  EXPECT_EQ(srv->port, 8000);
}

TEST(ParseArgsServerMode, LongHostFlagSetsHost) {
  Argv args{"--host", "localhost"};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *srv = std::get_if<ServerMode>(&cmd);
  ASSERT_NE(srv, nullptr);
  EXPECT_EQ(srv->host, "localhost");
  EXPECT_EQ(srv->port, 8000);
}

TEST(ParseArgsServerMode, ShortPortFlagSetsPort) {
  Argv args{"-p", "9000"};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *srv = std::get_if<ServerMode>(&cmd);
  ASSERT_NE(srv, nullptr);
  EXPECT_EQ(srv->host, "127.0.0.1");
  EXPECT_EQ(srv->port, 9000);
}

TEST(ParseArgsServerMode, LongPortFlagSetsPort) {
  Argv args{"--port", "9000"};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *srv = std::get_if<ServerMode>(&cmd);
  ASSERT_NE(srv, nullptr);
  EXPECT_EQ(srv->host, "127.0.0.1");
  EXPECT_EQ(srv->port, 9000);
}

TEST(ParseArgsServerMode, HostAndPortTogether) {
  Argv args{"--host", "0.0.0.0", "--port", "9000"};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *srv = std::get_if<ServerMode>(&cmd);
  ASSERT_NE(srv, nullptr);
  EXPECT_EQ(srv->host, "0.0.0.0");
  EXPECT_EQ(srv->port, 9000);
}

TEST(ParseArgsServerMode, NonNumericPortThrows) {
  Argv args{"--port", "abc"};
  EXPECT_THROW(parse_args(args.argc(), args.argv()), std::exception);
}

// ---------------------------------------------------------------------------
// ScfMode
// ---------------------------------------------------------------------------

TEST(ParseArgsScfMode, ShortFlagsSelectScfMode) {
  Argv args{"-d", "src", "-o", "out.scf", "-r", "2"};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *scf = std::get_if<ScfMode>(&cmd);
  ASSERT_NE(scf, nullptr);
  EXPECT_EQ(scf->dir, "src");
  EXPECT_EQ(scf->output_path, "out.scf");
  EXPECT_EQ(scf->recurse_depth, 2);
}

TEST(ParseArgsScfMode, LongFlagsSelectScfMode) {
  Argv args{"--input-dir", "src", "--output-path", "out.scf", "--recurse-depth", "5"};
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *scf = std::get_if<ScfMode>(&cmd);
  ASSERT_NE(scf, nullptr);
  EXPECT_EQ(scf->dir, "src");
  EXPECT_EQ(scf->output_path, "out.scf");
  EXPECT_EQ(scf->recurse_depth, 5);
}

TEST(ParseArgsScfMode, InputDirAloneUsesDefaultsForTheRest) {
  Argv args{"-d", "src"};
  ASSERT_PARSE_DOES_NOT_CRASH(args);
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *scf = std::get_if<ScfMode>(&cmd);
  ASSERT_NE(scf, nullptr);
  const ScfMode defaults{};
  EXPECT_EQ(scf->dir, "src");
  EXPECT_EQ(scf->output_path, defaults.output_path);
  EXPECT_EQ(scf->recurse_depth, defaults.recurse_depth);
}

TEST(ParseArgsScfMode, OutputPathAloneUsesDefaultsForTheRest) {
  Argv args{"-o", "out.scf"};
  ASSERT_PARSE_DOES_NOT_CRASH(args);
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *scf = std::get_if<ScfMode>(&cmd);
  ASSERT_NE(scf, nullptr);
  const ScfMode defaults{};
  EXPECT_EQ(scf->dir, defaults.dir);
  EXPECT_EQ(scf->output_path, "out.scf");
  EXPECT_EQ(scf->recurse_depth, defaults.recurse_depth);
}

TEST(ParseArgsScfMode, RecurseDepthDefaultsWhenOmitted) {
  Argv args{"-d", "src", "-o", "out.scf"};
  ASSERT_PARSE_DOES_NOT_CRASH(args);
  Command cmd = parse_args(args.argc(), args.argv());

  const auto *scf = std::get_if<ScfMode>(&cmd);
  ASSERT_NE(scf, nullptr);
  EXPECT_EQ(scf->dir, "src");
  EXPECT_EQ(scf->output_path, "out.scf");
  EXPECT_EQ(scf->recurse_depth, ScfMode{}.recurse_depth);
}

TEST(ParseArgsScfMode, NonNumericRecurseDepthThrows) {
  Argv args{"-d", "src", "-o", "out.scf", "-r", "deep"};
  EXPECT_THROW(parse_args(args.argc(), args.argv()), std::exception);
}

TEST(ParseArgsScfMode, PortWithScfFlagsThrows) {
  Argv args{"-d", "src", "-p", "9000"};
  EXPECT_THROW(parse_args(args.argc(), args.argv()), std::runtime_error);
}

TEST(ParseArgsScfMode, HostWithScfFlagsThrows) {
  Argv args{"-o", "out.scf", "-h", "localhost"};
  EXPECT_THROW(parse_args(args.argc(), args.argv()), std::runtime_error);
}

// ---------------------------------------------------------------------------
// Invalid input
// ---------------------------------------------------------------------------

TEST(ParseArgsErrors, UnknownFlagThrowsAndNamesIt) {
  Argv args{"--verbose"};
  try {
    parse_args(args.argc(), args.argv());
    FAIL() << "expected std::runtime_error";
  } catch (const std::runtime_error &e) {
    EXPECT_TRUE(contains(e.what(), "--verbose")) << "message was: " << e.what();
  }
}

TEST(ParseArgsErrors, PositionalArgumentThrows) {
  Argv args{"src"};
  EXPECT_THROW(parse_args(args.argc(), args.argv()), std::runtime_error);
}

struct FlagCase {
  const char *flag;
  // The short spelling the error message is expected to mention.
  const char *short_flag;
};

// Shows the flag, rather than raw bytes, in GoogleTest output and ctest test names.
void PrintTo(const FlagCase &c, std::ostream *os) { *os << c.flag; }

class ParseArgsMissingValue : public ::testing::TestWithParam<FlagCase> {};

TEST_P(ParseArgsMissingValue, ThrowsRuntimeErrorNamingTheFlag) {
  const FlagCase &param = GetParam();
  Argv args{param.flag};
  try {
    parse_args(args.argc(), args.argv());
    FAIL() << param.flag << " with no value should throw std::runtime_error";
  } catch (const std::runtime_error &e) {
    EXPECT_TRUE(contains(e.what(), param.short_flag))
        << "error for " << param.flag << " should mention " << param.short_flag
        << ", message was: " << e.what();
  }
}

INSTANTIATE_TEST_SUITE_P(
    AllFlags, ParseArgsMissingValue,
    ::testing::Values(FlagCase{"-h", "-h"}, FlagCase{"--host", "-h"},
                      FlagCase{"-p", "-p"}, FlagCase{"--port", "-p"},
                      FlagCase{"-d", "-d"}, FlagCase{"--input-dir", "-d"},
                      FlagCase{"-o", "-o"}, FlagCase{"--output-path", "-o"},
                      FlagCase{"-r", "-r"}, FlagCase{"--recurse-depth", "-r"}),
    [](const ::testing::TestParamInfo<FlagCase> &info) {
      std::string name;
      for (char c : std::string_view(info.param.flag))
        if (c != '-')
          name += c;
      return name;
    });

} // namespace
