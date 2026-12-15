// Smoke tests for the sourcequery binary: run a few basic invocations of the real
// program and check its exit status and output. Each invocation is its own process,
// so a crash fails only that test.
#include <gtest/gtest.h>

#include <sys/wait.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>

#ifndef SOURCEQUERY_BIN
#error "SOURCEQUERY_BIN must be the path of the sourcequery binary (the makefile sets it)"
#endif

namespace fs = std::filesystem;

namespace {

struct RunResult {
  // -1 when the program did not exit normally, e.g. it was killed by a signal.
  int exit_status;
  // stdout and stderr combined.
  std::string output;
};

std::string shell_quote(const std::string &arg) {
  std::string quoted = "'";
  for (char c : arg)
    quoted += (c == '\'') ? std::string("'\\''") : std::string(1, c);
  return quoted + "'";
}

RunResult run(std::initializer_list<std::string> args, const std::string &input = "") {
  std::string command = shell_quote(SOURCEQUERY_BIN);
  for (const auto &arg : args)
    command += " " + shell_quote(arg);
  command = "printf %s " + shell_quote(input) + " | " + command + " 2>&1";

  RunResult result{-1, ""};
  FILE *pipe = popen(command.c_str(), "r");
  if (pipe == nullptr)
    return result;
  char buffer[4096];
  size_t n;
  while ((n = std::fread(buffer, 1, sizeof buffer, pipe)) > 0)
    result.output.append(buffer, n);
  const int status = pclose(pipe);
  if (status != -1 && WIFEXITED(status))
    result.exit_status = WEXITSTATUS(status);
  return result;
}

bool starts_with(const std::string &s, const std::string &prefix) {
  return s.compare(0, prefix.size(), prefix) == 0;
}

class SmokeTest : public ::testing::Test {
protected:
  void SetUp() override {
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = fs::temp_directory_path() / "sourcequery-tests" / info->test_suite_name() /
            info->name();
    src_ = root_ / "src";
    out_ = root_ / "out.scf";
    fs::remove_all(root_);
    fs::create_directories(src_ / "sub");
    std::ofstream(src_ / "main.cpp") << "int main() { return 0; }\n";
    std::ofstream(src_ / "sub" / "helper.cpp") << "void helper() {}\n";
  }

  void TearDown() override { fs::remove_all(root_); }

  fs::path root_;
  fs::path src_;
  fs::path out_;
};

TEST_F(SmokeTest, NoArgumentsReadsQueriesFromStdin) {
  const RunResult r = run({}, "SELECT 'query-ready' AS state;\n.quit\n");
  EXPECT_EQ(r.exit_status, 0) << r.output;
  EXPECT_NE(r.output.find("query-ready"), std::string::npos) << r.output;
}

TEST_F(SmokeTest, QueryPackReportsErrorsAndRunsLaterQueries) {
  const auto pack = root_ / "checks pack.sql";
  std::ofstream(pack) << "-- SQL pack with a middle failure\n"
                         "SELECT 'before; failure' AS first;\n"
                         "SELECT missing FROM files;\n"
                         "SELECT 'recovered' AS last;\n";
  const RunResult r = run({src_.string(), "--pack", pack.string(), "--jobs", "2"});
  EXPECT_EQ(r.exit_status, 1) << r.output;
  const auto first = r.output.find("== Query 1 (");
  const auto failure = r.output.find("error: Query 2 (");
  const auto last = r.output.find("== Query 3 (");
  ASSERT_NE(first, std::string::npos) << r.output;
  ASSERT_NE(failure, std::string::npos) << r.output;
  ASSERT_NE(last, std::string::npos) << r.output;
  EXPECT_LT(first, failure) << r.output;
  EXPECT_LT(failure, last) << r.output;
  EXPECT_NE(r.output.find("before; failure"), std::string::npos) << r.output;
  EXPECT_NE(r.output.find("recovered"), std::string::npos) << r.output;
}

TEST_F(SmokeTest, FollowsAParameterThroughTwoFiles) {
  std::ofstream(src_ / "send.cpp") << "void send(int x) { int label = x; render(label); }\n";
  std::ofstream(src_ / "sub" / "render.cpp") << "void render(int text) { display(text); }\n";
  const RunResult r = run({"-p", "name=x", src_.string(), "-q",
      "TRACE PARAMETER :name IN 'send' FILE 'send.cpp' TO 'display';"});
  ASSERT_EQ(r.exit_status, 0) << r.output;
  EXPECT_NE(r.output.find("sub/render.cpp"), std::string::npos) << r.output;
  EXPECT_NE(r.output.find("display"), std::string::npos) << r.output;
  EXPECT_NE(r.output.find("send.cpp"), std::string::npos) << r.output;
}

TEST(SmokeExample, AgendaTourRunsInShellAndCi) {
  const std::string example = "examples/agenda";
  const auto tour_path = example + "/tour.sql";
  std::ifstream tour(tour_path);
  ASSERT_TRUE(tour.is_open()) << tour_path;
  const std::string script{std::istreambuf_iterator<char>(tour), std::istreambuf_iterator<char>()};

  const RunResult shell = run({example}, script);
  ASSERT_EQ(shell.exit_status, 0) << shell.output;
  EXPECT_NE(shell.output.find("agenda.js:4:8 label [agenda-entry]"), std::string::npos)
      << shell.output;
  EXPECT_NE(shell.output.find("label [caption-handoff] This helper adds the agenda prefix"),
            std::string::npos)
      << shell.output;
  EXPECT_NE(shell.output.find("destination  reached"), std::string::npos) << shell.output;

  const RunResult trace =
      run({example, "-q", "TRACE PARAMETER 'title' IN 'buildCard' FILE 'agenda.js'"});
  ASSERT_EQ(trace.exit_status, 0) << trace.output;
  EXPECT_NE(trace.output.find("caption.js:1 formatCaption(text)"), std::string::npos)
      << trace.output;
  EXPECT_NE(trace.output.find("label [caption-handoff]"), std::string::npos) << trace.output;

  const RunResult pack =
      run({example, "--pack", tour_path, "--jobs", "2", "--strict", "--status-json"});
  ASSERT_EQ(pack.exit_status, 0) << pack.output;
  EXPECT_NE(pack.output.find(R"("complete":true)"), std::string::npos) << pack.output;
  EXPECT_NE(pack.output.find(R"("labels":[{"row":1,"path":"agenda.js",)"
                             R"("line":4,"column":8,"rule":"agenda-entry")"),
            std::string::npos)
      << pack.output;
  EXPECT_NE(pack.output.find(R"("labels":[{"row":2,"path":"caption.js",)"
                             R"("line":7,"column":12,"rule":"caption-handoff")"),
            std::string::npos)
      << pack.output;
}

TEST_F(SmokeTest, HostAndPortAreHonoured) {
  const RunResult r = run({"--host", "0.0.0.0", "--port", "9000"});
  EXPECT_EQ(r.exit_status, 0) << r.output;
  EXPECT_EQ(r.output, "Starting server at host: 0.0.0.0 at port: 9000\n");
}

TEST_F(SmokeTest, ScfModeRunsWithEveryOptionSet) {
  const RunResult r = run({"-d", src_.string(), "-o", out_.string(), "-r", "2"});
  EXPECT_EQ(r.exit_status, 0) << r.output;
  EXPECT_EQ(r.output, "Reading dir: " + src_.string() + " and outputting to: " +
                          out_.string() + " with recursion depth: 2\n");
}

TEST_F(SmokeTest, ScfModeRunsWithOnlyAnInputDir) {
  const RunResult r = run({"-d", src_.string()});
  EXPECT_EQ(r.exit_status, 0) << r.output;
  EXPECT_EQ(r.output, "Reading dir: " + src_.string() +
                          " and outputting to: (unset) with recursion depth: 0\n");
}

TEST_F(SmokeTest, UnknownArgumentIsRejected) {
  const RunResult r = run({"--bogus"});
  EXPECT_EQ(r.exit_status, 2) << r.output;
  EXPECT_NE(r.output.find("--bogus"), std::string::npos) << r.output;
}

TEST_F(SmokeTest, FlagWithoutAValueIsRejected) {
  const RunResult r = run({"--port"});
  EXPECT_EQ(r.exit_status, 1) << r.output;
  EXPECT_TRUE(starts_with(r.output, "Error: ")) << r.output;
}

TEST_F(SmokeTest, ServerAndScfOptionsTogetherAreRejected) {
  const RunResult r = run({"-d", src_.string(), "--port", "9000"});
  EXPECT_EQ(r.exit_status, 1) << r.output;
  EXPECT_EQ(r.output, "Error: Cannot use host and port arguments in ScfMode\n");
}

} // namespace
