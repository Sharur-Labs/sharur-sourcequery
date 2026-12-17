// Smoke tests for the sourcequery binary: run a few basic invocations of the real
// program and check its exit status and output. Each invocation is its own process,
// so a crash fails only that test.
#include <gtest/gtest.h>

#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <regex>
#include <string>
#include <string_view>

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

class PtyShell {
public:
  explicit PtyShell(const fs::path &source, unsigned short columns) {
    const winsize size{24, columns, 0, 0};
    child_ = forkpty(&master_, nullptr, nullptr, &size);
    if (child_ == 0) {
      setenv("TERM", "xterm-256color", 1);
      setenv("LC_ALL", "C.UTF-8", 1);
      execl(SOURCEQUERY_BIN, SOURCEQUERY_BIN, source.c_str(), static_cast<char *>(nullptr));
      _exit(127);
    }
  }

  ~PtyShell() {
    if (child_ > 0) {
      kill(child_, SIGKILL);
      waitpid(child_, nullptr, 0);
    }
    if (master_ >= 0) {
      close(master_);
    }
  }

  bool started() const { return child_ > 0; }
  const std::string &transcript() const { return transcript_; }

  bool resize(unsigned short columns) const {
    const winsize size{24, columns, 0, 0};
    return ioctl(master_, TIOCSWINSZ, &size) == 0;
  }

  bool send(std::string_view keys) const {
    while (!keys.empty()) {
      const auto n = write(master_, keys.data(), keys.size());
      if (n <= 0) {
        return false;
      }
      keys.remove_prefix(static_cast<std::size_t>(n));
    }
    return true;
  }

  bool expect(std::string_view text) {
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    while (true) {
      const auto found = transcript_.find(text, consumed_);
      if (found != std::string::npos) {
        consumed_ = found + text.size();
        return true;
      }
      if (read(deadline) != Read::data) {
        return false;
      }
    }
  }

  int finish() {
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    Read result;
    do {
      result = read(deadline);
    } while (result == Read::data);
    if (result != Read::closed) {
      return -1;
    }
    int status = 0;
    if (waitpid(child_, &status, 0) != child_) {
      return -1;
    }
    child_ = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  }

private:
  using Clock = std::chrono::steady_clock;
  enum class Read { data, closed, timeout };

  Read read(Clock::time_point deadline) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
    pollfd event{master_, POLLIN, 0};
    if (ms.count() <= 0 || poll(&event, 1, static_cast<int>(ms.count())) <= 0) {
      return Read::timeout;
    }
    char buffer[4096];
    const auto n = ::read(master_, buffer, sizeof buffer);
    if (n <= 0) {
      // Linux PTY masters report EIO when the slave has closed.
      return n == 0 || errno == EIO ? Read::closed : Read::timeout;
    }
    transcript_.append(buffer, static_cast<std::size_t>(n));
    return Read::data;
  }

  pid_t child_ = -1;
  int master_ = -1;
  std::string transcript_;
  std::size_t consumed_ = 0;
};

class SmokeTest : public ::testing::Test {
protected:
  void SetUp() override {
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ = fs::temp_directory_path() / "sourcequery-tests" / info->test_suite_name() /
            info->name();
    src_ = root_ / "src";
    fs::remove_all(root_);
    fs::create_directories(src_ / "sub");
  }

  void TearDown() override { fs::remove_all(root_); }

  fs::path root_;
  fs::path src_;
};

TEST_F(SmokeTest, NoArgumentsReadsQueriesFromStdin) {
  const RunResult r = run({}, "SELECT 'query-ready' AS state;\n.quit\n");
  EXPECT_EQ(r.exit_status, 0) << r.output;
  EXPECT_NE(r.output.find("query-ready"), std::string::npos) << r.output;
  EXPECT_EQ(r.output.find("sourcequery> "), std::string::npos) << r.output;
  EXPECT_EQ(r.output.find("Sourcequery. Enter .help"), std::string::npos) << r.output;
}

TEST_F(SmokeTest, TerminalCompletesQueriesAndParametersAgainstTheIndex) {
  std::ofstream(src_ / "greeting.js") << "function greet(name) { show(name); }\n";
  PtyShell shell(src_, 100);
  ASSERT_TRUE(shell.started());
  ASSERT_TRUE(shell.expect("sourcequery> ")) << shell.transcript();
  ASSERT_TRUE(shell.send("OVER\t;\n"));
  ASSERT_TRUE(shell.expect("function_name")) << shell.transcript();
  ASSERT_TRUE(shell.expect("(name)")) << shell.transcript();
  ASSERT_TRUE(shell.expect("sourcequery> ")) << shell.transcript();
  ASSERT_TRUE(shell.send("LOC\t ':na\t;\n"));
  ASSERT_TRUE(shell.expect("argument_position")) << shell.transcript();
  ASSERT_TRUE(shell.expect("show")) << shell.transcript();
  ASSERT_TRUE(shell.expect("sourcequery> ")) << shell.transcript();
  ASSERT_TRUE(shell.send("TRACE PARAMETER\n"));
  ASSERT_TRUE(shell.expect("   ...> ")) << shell.transcript();
  ASSERT_TRUE(shell.send("'na\t IN 'gre\t;\n"));
  ASSERT_TRUE(shell.expect("show")) << shell.transcript();
  ASSERT_TRUE(shell.expect("sourcequery> ")) << shell.transcript();
  ASSERT_TRUE(shell.send(".quit\n"));
  EXPECT_EQ(shell.finish(), 0) << shell.transcript();
}

TEST_F(SmokeTest, TerminalWrapsEditsAndRecallsHistory) {
  PtyShell shell(src_, 24);
  ASSERT_TRUE(shell.started());
  ASSERT_TRUE(shell.expect("sourcequery> ")) << shell.transcript();

  ASSERT_TRUE(shell.send("SELECT 'wrong and deliberately long terminal editing text' AS marker;"));
  ASSERT_TRUE(shell.send("\x01" "\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C"
                         "\x04\x04\x04\x04\x04" "right\n"));
  ASSERT_TRUE(shell.expect("\r\nright and deliberately long terminal editing text\r\n"
                           "sourcequery> ")) << shell.transcript();
  // Returning to the start of a wrapped line requires moving up across terminal rows.
  EXPECT_TRUE(std::regex_search(shell.transcript(), std::regex("\x1b\\[[0-9]*A")))
      << shell.transcript();

  ASSERT_TRUE(shell.send("\x1b[A\n"));
  ASSERT_TRUE(shell.expect("\r\nright and deliberately long terminal editing text\r\n"
                           "sourcequery> ")) << shell.transcript();
  ASSERT_TRUE(shell.send("SELECT 'scratch' AS edited;\x1b[A\x1b[B\n"));
  ASSERT_TRUE(shell.expect("\r\nscratch\r\nsourcequery> ")) << shell.transcript();

  ASSERT_TRUE(shell.send("\x04"));
  EXPECT_EQ(shell.finish(), 0) << shell.transcript();
}

TEST_F(SmokeTest, TerminalEditsUtf8OnAResizedContinuationLine) {
  PtyShell shell(src_, 60);
  ASSERT_TRUE(shell.started());
  ASSERT_TRUE(shell.expect("sourcequery> ")) << shell.transcript();
  ASSERT_TRUE(shell.resize(17));
  ASSERT_TRUE(shell.send("SELECT\n"));
  ASSERT_TRUE(shell.expect("   ...> ")) << shell.transcript();

  ASSERT_TRUE(shell.send(" '界éx and a deliberately long continuation' AS utf8;"
                         "\x01\x06\x06\x06\x06\x04" "z\n"));
  ASSERT_TRUE(shell.expect("\r\n界éz and a deliberately long continuation\r\n"
                           "sourcequery> ")) << shell.transcript();
  ASSERT_TRUE(shell.send(".quit\n"));
  EXPECT_EQ(shell.finish(), 0) << shell.transcript();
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

TEST_F(SmokeTest, LocatesParameterUsesWithLiteralAndBoundNames) {
  std::ofstream(src_ / "send.cpp")
      << "void send(int label) {\n  ready(label);\n  int alias = label;\n  prepare(alias);\n}\n";
  const auto quoted = run({src_.string(), "-q", "LOCATE ':label'"});
  const auto bound = run({src_.string(), "-p", "name=label", "-q", "LOCATE :name"});
  EXPECT_EQ(quoted.exit_status, 0) << quoted.output;
  EXPECT_EQ(bound.exit_status, 0) << bound.output;
  EXPECT_EQ(bound.output, quoted.output);
  EXPECT_NE(quoted.output.find("argument_position"), std::string::npos) << quoted.output;
  EXPECT_NE(quoted.output.find("send.cpp"), std::string::npos) << quoted.output;
  EXPECT_NE(quoted.output.find("ready"), std::string::npos) << quoted.output;
  EXPECT_NE(quoted.output.find("prepare"), std::string::npos) << quoted.output;
  EXPECT_NE(quoted.output.find("alias"), std::string::npos) << quoted.output;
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
  EXPECT_NE(trace.output.find("board.js:1 makeCard(label)"), std::string::npos) << trace.output;
  EXPECT_NE(trace.output.find("assigned caption at agenda.js:5:11"), std::string::npos)
      << trace.output;
  EXPECT_NE(trace.output.find("label [caption-handoff]"), std::string::npos) << trace.output;
  EXPECT_NE(trace.output.find("label [caption-sequence]"), std::string::npos) << trace.output;

  const RunResult named = run({example, "-q", ":query", "--param",
                               "query=TRACE PARAMETER 'title' IN 'buildCard'",
                               "--strict", "--status-json"});
  ASSERT_EQ(named.exit_status, 0) << named.output;
  EXPECT_NE(named.output.find(R"("rule":"caption-handoff")"), std::string::npos) << named.output;

  const RunResult pack =
      run({example, "--pack", tour_path, "--jobs", "2", "--strict", "--status-json"});
  ASSERT_EQ(pack.exit_status, 0) << pack.output;
  EXPECT_NE(pack.output.find(R"("complete":true)"), std::string::npos) << pack.output;
  EXPECT_NE(pack.output.find(R"("labels":[{"row":1,"path":"agenda.js",)"
                             R"("line":4,"column":8,"rule":"agenda-entry")"),
            std::string::npos)
      << pack.output;
  EXPECT_NE(pack.output.find(R"("labels":[{"row":1,"path":"agenda.js",)"
                             R"("line":5,"column":21,"rule":"agenda-title-input")"),
            std::string::npos)
      << pack.output;
  EXPECT_NE(pack.output.find(R"({"row":2,"path":"caption.js",)"
                             R"("line":7,"column":12,"rule":"caption-handoff")"),
            std::string::npos)
      << pack.output;
  EXPECT_NE(pack.output.find(R"({"row":2,"path":"caption.js",)"
                             R"("line":7,"column":12,"rule":"caption-sequence")"),
            std::string::npos)
      << pack.output;
}

TEST_F(SmokeTest, RepositoryRuleLabelsCallsInEveryNewLanguage) {
  const auto typed = "class Card { void show(int title) { display(title); } }\n";
  std::ofstream(src_ / "Card.java") << typed;
  std::ofstream(src_ / "Card.cs") << typed;
  std::ofstream(src_ / "card.rb") << "class Card\n  def show(title)\n    display title\n  end\nend\n";
  std::ofstream(src_ / "tour.sq")
      << "RULE 'display-call' WHEN BUILTIN = 'CALLS FROM' AND CALLEE = 'display' "
         "EMIT 'Look at the title';\n";

  const auto result = run({src_.string(), "--strict", "--status-json", "-q", "CALLS FROM 'show'"});
  ASSERT_EQ(result.exit_status, 0) << result.output;
  for (const std::string path : {"Card.java", "Card.cs", "card.rb"}) {
    EXPECT_NE(result.output.find("\"path\":\"" + path + "\""), std::string::npos) << result.output;
  }
  EXPECT_NE(result.output.find(R"("rule":"display-call")"), std::string::npos) << result.output;
}

TEST_F(SmokeTest, UnknownArgumentIsRejected) {
  const RunResult r = run({"--bogus"});
  EXPECT_EQ(r.exit_status, 2) << r.output;
  EXPECT_NE(r.output.find("--bogus"), std::string::npos) << r.output;
}

TEST_F(SmokeTest, FlagWithoutAValueIsRejected) {
  const RunResult r = run({"-p"});
  EXPECT_EQ(r.exit_status, 2) << r.output;
  EXPECT_NE(r.output.find("missing value for -p"), std::string::npos) << r.output;
}

} // namespace
