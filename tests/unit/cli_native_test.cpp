#include "native/cli.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;

struct Invocation {
  int status;
  std::string output;
  std::string errors;
};

class InputWithEdit : public std::streambuf {
public:
  InputWithEdit(std::string before, std::function<void()> edit, std::string after)
      : segments_{std::move(before), std::move(after)}, edit_(std::move(edit)) {}

private:
  int_type underflow() override {
    if (next_ == segments_.size()) {
      return traits_type::eof();
    }
    if (next_ == 1) {
      edit_();
    }
    auto &segment = segments_[next_++];
    if (segment.empty()) {
      return traits_type::eof();
    }
    setg(segment.data(), segment.data(), segment.data() + segment.size());
    return traits_type::to_int_type(segment.front());
  }

  std::array<std::string, 2> segments_;
  std::function<void()> edit_;
  std::size_t next_ = 0;
};

class NativeCliTest : public ::testing::Test {
protected:
  void SetUp() override {
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    root_ =
        fs::temp_directory_path() / "sourcequery-tests" / info->test_suite_name() / info->name();
    fs::remove_all(root_);
    fs::create_directories(root_);
  }

  void TearDown() override { fs::remove_all(root_); }

  void write(const fs::path &relative, const std::string &source) const {
    fs::create_directories((root_ / relative).parent_path());
    std::ofstream(root_ / relative, std::ios::binary) << source;
  }

  Invocation invoke(std::vector<std::string> arguments, const std::string &script = {}) const {
    std::istringstream input(script);
    return invoke(std::move(arguments), input);
  }

  Invocation invoke(std::vector<std::string> arguments, std::istream &input) const {
    arguments.insert(arguments.begin(), {"sourcequery", root_.string()});
    std::vector<char *> argv;
    for (auto &argument : arguments) {
      argv.push_back(argument.data());
    }
    std::ostringstream output;
    std::ostringstream errors;
    const auto status = sq::run(static_cast<int>(argv.size()), argv.data(), input, output, errors);
    return {status, output.str(), errors.str()};
  }

  void write_greetings() const {
    write("compose.js", "import { addSalutation } from './salutation.js';\n"
                        "function greet(name) {\n"
                        "  const recipient = name;\n"
                        "  return addSalutation(recipient);\n"
                        "}\n");
    write("salutation.js", "import { frame } from './frame.js';\n"
                           "export function addSalutation(person) {\n"
                           "  const message = 'Hello, ' + person;\n"
                           "  return frame(message);\n"
                           "}\n");
    write("frame.js", "export function frame(text) { return '[' + text + ']'; }\n");
    write("preview.js", "import { frame } from './frame.js';\n"
                        "function greet(name) { return frame(name); }\n");
  }

  fs::path root_;
};

TEST_F(NativeCliTest, HelpDocumentsVersionAndLegacyShortOptions) {
  const auto help = invoke({"--help"});
  EXPECT_EQ(help.status, 0);
  EXPECT_NE(help.output.find("--version"), std::string::npos);
  EXPECT_NE(help.output.find("--format tree|classic"), std::string::npos);
  EXPECT_NE(help.output.find("-h ADDRESS or -p NUMBER"), std::string::npos);

  const auto version = invoke({"--version"});
  EXPECT_EQ(version.status, 0);
  EXPECT_EQ(version.output, "sourcequery 0.1\n");
  EXPECT_TRUE(version.errors.empty());
}

TEST_F(NativeCliTest, PacksAndRepeatedQueriesReportOrderedResultsAndFailures) {
  write("card.js", "function browse(label) { return label; }\n");
  write("checks pack.sql", "-- comment with a semicolon;\n"
                           "SELECT\n"
                           "  :label || ';tail' AS packed;\n"
                           "SELECT missing FROM files;\n"
                           "SELECT path FROM files WHERE 0\n");
  const auto pack = (root_ / "checks pack.sql").string();
  const auto result = invoke({"--query", "SELECT 'first' AS initial", "--pack", pack, "--jobs", "3",
                              "--param", "label=bound", "-q", "SELECT 'after' AS last"});
  EXPECT_EQ(result.status, 1);
  const auto first = result.output.find("== Query 1 ==\n");
  const auto packed = result.output.find("== Query 2 (" + pack + ":2) ==\n");
  const auto failed = result.output.find("== Query 3 (" + pack + ":4) ==\nStatus: error\n");
  const auto empty = result.output.find("== Query 4 (" + pack + ":5) ==\n");
  const auto last = result.output.find("== Query 5 ==\n");
  ASSERT_NE(first, std::string::npos);
  ASSERT_NE(packed, std::string::npos);
  ASSERT_NE(failed, std::string::npos);
  ASSERT_NE(empty, std::string::npos);
  ASSERT_NE(last, std::string::npos);
  EXPECT_LT(first, packed);
  EXPECT_LT(packed, failed);
  EXPECT_LT(failed, empty);
  EXPECT_LT(empty, last);
  EXPECT_NE(result.output.find("bound;tail"), std::string::npos);
  EXPECT_NE(result.output.find("Status: ok (0 rows)"), std::string::npos);
  EXPECT_NE(result.output.find("after"), std::string::npos);
  EXPECT_NE(result.errors.find("error: Query 3 (" + pack + ":4):"), std::string::npos);
  EXPECT_NE(result.errors.find("missing"), std::string::npos);
}

TEST_F(NativeCliTest, RejectsPackShellCommandsAndInvalidJobCounts) {
  write("unsafe.sql", "SELECT 7;\n  .quit\n");
  const auto rejected = invoke({"--pack", (root_ / "unsafe.sql").string()});
  EXPECT_EQ(rejected.status, 1);
  EXPECT_TRUE(rejected.output.empty());
  EXPECT_NE(rejected.errors.find("unsafe.sql:2: shell commands are not allowed"),
            std::string::npos);

  const auto jobs = invoke({"--jobs=9", "-q", "SELECT 1"});
  EXPECT_EQ(jobs.status, 2);
  EXPECT_NE(jobs.errors.find("jobs must be between 1 and 8"), std::string::npos);
  EXPECT_EQ(invoke({"--jobs", "2"}).status, 2);
}

TEST_F(NativeCliTest, StandaloneQueryKeepsPlainOutput) {
  const auto standalone = invoke({"--jobs", "2", "-q", "SELECT 3 AS value"});
  EXPECT_EQ(standalone.status, 0) << standalone.errors;
  EXPECT_EQ(standalone.output, "value\n-----\n3\n");
}

TEST_F(NativeCliTest, JsonStatusesKeepIdsCoverageAndZeroRowSuccessDistinct) {
  write("card.js", "function browse(label) { return label; }\n");
  write("statuses pack.sql", "-- id: inventory\nSELECT path FROM files;\n"
                             "-- id: invalid\nSELECT missing FROM files;\n"
                             "-- id: empty\nSELECT path FROM files WHERE 0;\n");
  const auto path = (root_ / "statuses pack.sql").string();
  const auto serial = invoke({"--pack", path, "--status-json", "--jobs", "1"});
  const auto parallel = invoke({"--pack", path, "--status-json", "--jobs", "3"});
  EXPECT_EQ(serial.status, 1);
  EXPECT_EQ(parallel.status, 1);
  EXPECT_EQ(serial.output, parallel.output);
  EXPECT_EQ(serial.errors, parallel.errors);
  EXPECT_NE(
      serial.output.find("{\"type\":\"coverage\",\"indexed_files\":1,"
                         "\"parse_error_files\":0,\"discovery_warnings\":0,\"complete\":true}\n"),
      std::string::npos);
  EXPECT_NE(serial.output.find("\"id\":\"inventory\",\"index\":1,\"status\":\"ok\""),
            std::string::npos);
  EXPECT_NE(serial.output.find("\"id\":\"invalid\",\"index\":2,\"status\":\"error\""),
            std::string::npos);
  EXPECT_NE(serial.output.find("\"id\":\"empty\",\"index\":3,\"status\":\"ok\""),
            std::string::npos);
  EXPECT_NE(serial.output.find("\"line\":6,\"rows\":0}"), std::string::npos);
  EXPECT_NE(serial.errors.find("error: Query 2 [invalid]"), std::string::npos);
  EXPECT_EQ(serial.output.find("== Query"), std::string::npos);
}

TEST_F(NativeCliTest, StrictModeReportsIncompleteIndexButKeepsSuccessfulQueryStatus) {
  write("partial.py", "def broken(:\n  pass\n");
  write("skipped.js", std::string(1, static_cast<char>(0xff)));
  const auto result = invoke({"--strict", "--status-json", "-q", "SELECT path FROM files WHERE 0"});
  EXPECT_EQ(result.status, 1);
  EXPECT_NE(
      result.output.find("\"parse_error_files\":1,\"discovery_warnings\":1,\"complete\":false"),
      std::string::npos);
  EXPECT_NE(result.output.find("\"id\":\"query-1\",\"index\":1,\"status\":\"ok\""),
            std::string::npos);
  EXPECT_NE(result.output.find("\"rows\":0"), std::string::npos);
  EXPECT_NE(result.errors.find("incomplete index"), std::string::npos);
}

TEST_F(NativeCliTest, StrictModeRejectsAnEmptyIndexWhileNonstrictKeepsTheResult) {
  write("checks.sql", "-- id: coverage-check\nSELECT path FROM files;\n");
  const auto path = (root_ / "checks.sql").string();
  const auto nonstrict = invoke({"--status-json", "--pack", path});
  const auto strict = invoke({"--strict", "--status-json", "--pack", path});
  EXPECT_EQ(nonstrict.status, 0);
  EXPECT_EQ(strict.status, 1);
  EXPECT_EQ(nonstrict.output, strict.output);
  EXPECT_NE(strict.output.find("\"indexed_files\":0,\"parse_error_files\":0,"
                               "\"discovery_warnings\":0,\"complete\":false"),
            std::string::npos);
  EXPECT_NE(strict.output.find("\"id\":\"coverage-check\",\"index\":1,\"status\":\"ok\""),
            std::string::npos);
  EXPECT_NE(strict.output.find("\"rows\":0"), std::string::npos);
  EXPECT_NE(strict.errors.find("no indexed source files"), std::string::npos);
}

TEST_F(NativeCliTest, StrictModeRejectsResultTruncationButAllowsExplicitLimits) {
  write("card.js", "function browse(label) { return label; }\n");
  const std::string large = "WITH RECURSIVE seq(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM seq "
                            "WHERE x<1001) SELECT x FROM seq";
  const auto nonstrict = invoke({"--status-json", "-q", large});
  EXPECT_EQ(nonstrict.status, 0);
  const auto strict = invoke({"--strict", "--status-json", "-q", large});
  EXPECT_EQ(strict.status, 1);
  EXPECT_NE(strict.output.find("\"status\":\"truncated\""), std::string::npos);
  EXPECT_NE(strict.output.find("\"rows\":1000"), std::string::npos);
  const auto limited = invoke({"--strict", "--status-json", "-q", large + " LIMIT 0"});
  EXPECT_EQ(limited.status, 0);
  EXPECT_NE(limited.output.find("\"status\":\"ok\""), std::string::npos);
  EXPECT_NE(limited.output.find("\"rows\":0"), std::string::npos);
}

TEST_F(NativeCliTest, RowExpectationsDetectChangedResultsAtMultipleWorkerCounts) {
  write("cards.js", "function browse(label) { render(label); }\n");
  write("checks.sql", "-- id: render\n-- expect-rows: 1\nCALLS TO 'render';\n"
                      "-- id: preview\n-- expect-rows: 0\nCALLS TO 'preview';\n");
  const auto path = (root_ / "checks.sql").string();
  const auto checked = [&](const char *jobs) {
    return invoke({"--pack", path, "--check-expectations", "--status-json", "--jobs", jobs});
  };
  const auto serial = checked("1");
  const auto parallel = checked("3");
  ASSERT_EQ(serial.status, 0) << serial.errors;
  EXPECT_EQ(parallel.status, 0) << parallel.errors;
  EXPECT_EQ(serial.output, parallel.output);
  EXPECT_NE(
      serial.output.find(R"("expectation":{"status":"passed","expected_rows":1,"actual_rows":1})"),
      std::string::npos);
  EXPECT_NE(
      serial.output.find(R"("expectation":{"status":"passed","expected_rows":0,"actual_rows":0})"),
      std::string::npos);

  write("cards.js", "function browse(label) { preview(label); }\n");
  const auto unchecked = invoke({"--pack", path, "--strict", "--status-json"});
  EXPECT_EQ(unchecked.status, 0) << unchecked.errors;
  EXPECT_EQ(unchecked.output.find("expectation"), std::string::npos);
  const auto failed = checked("3");
  EXPECT_EQ(failed.status, 1);
  EXPECT_EQ(failed.output, checked("1").output);
  EXPECT_NE(failed.output.find(R"("id":"render","index":1,"status":"ok")"), std::string::npos);
  EXPECT_NE(
      failed.output.find(R"("expectation":{"status":"failed","expected_rows":1,"actual_rows":0})"),
      std::string::npos);
  EXPECT_NE(
      failed.output.find(R"("expectation":{"status":"failed","expected_rows":0,"actual_rows":1})"),
      std::string::npos);
  EXPECT_NE(failed.errors.find("Row expectation failed (expected 1, returned 0)"),
            std::string::npos);
}

TEST_F(NativeCliTest, RowExpectationsRequireCompleteEvidence) {
  write("cards.js", "function browse(label) { render(label); }\n");
  write("checks.sql", "-- expect-rows: 1000\n"
                      "WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE x<1001) "
                      "SELECT x FROM n;\n"
                      "-- expect-rows: 0\nSELECT missing FROM files;\n");
  const auto path = (root_ / "checks.sql").string();
  const auto checked = [&] {
    return invoke({"--pack", path, "--check-expectations", "--status-json", "--jobs", "2"});
  };
  const auto unavailable = checked();
  EXPECT_EQ(unavailable.status, 1);
  EXPECT_NE(
      unavailable.output.find(
          R"("status":"incomplete","expected_rows":1000,"actual_rows":1000,"reason":"truncated result")"),
      std::string::npos);
  EXPECT_NE(
      unavailable.output.find(
          R"("status":"incomplete","expected_rows":0,"actual_rows":null,"reason":"query error")"),
      std::string::npos);

  write("partial.py", "def broken(:\n  pass\n");
  write("skipped.js", std::string(1, static_cast<char>(0xff)));
  write("checks.sql", "-- expect-rows: 0\nSELECT path FROM files WHERE 0;\n");
  const auto partial = checked();
  EXPECT_EQ(partial.status, 1);
  EXPECT_NE(
      partial.output.find(
          R"("status":"incomplete","expected_rows":0,"actual_rows":0,"reason":"incomplete index")"),
      std::string::npos);
  EXPECT_NE(
      partial.errors.find("Row expectation incomplete (expected 0, returned 0, incomplete index)"),
      std::string::npos);
}

TEST_F(NativeCliTest, RowExpectationOptInRequiresAnAnnotatedPack) {
  const auto standalone = invoke({"--check-expectations", "-q", "SELECT 1"});
  EXPECT_NE(standalone.status, 0);
  EXPECT_NE(standalone.errors.find("--check-expectations requires --pack"), std::string::npos);

  write("missing.sql", "-- expect-row: 1\nSELECT 1;\n");
  const auto path = (root_ / "missing.sql").string();
  const auto rejected = invoke({"--pack", path, "--check-expectations"});
  EXPECT_NE(rejected.status, 0);
  EXPECT_NE(rejected.errors.find("requires at least one -- expect-rows:"), std::string::npos);
  EXPECT_TRUE(rejected.output.empty());
}

TEST_F(NativeCliTest, RowExpectationOptInRejectsMissingColonEvenWithValidAnnotations) {
  write("cards.js", "function browse(label) { render(label); }\n");
  write("mixed.sql", "-- id: zero\n-- expect-rows: 0\nSELECT * FROM functions WHERE 0;\n"
                     "-- id: malformed\n-- expect-rows 0\nSELECT 1;\n");
  const auto path = (root_ / "mixed.sql").string();
  const auto unchecked = invoke({"--pack", path, "--status-json", "--strict"});
  EXPECT_EQ(unchecked.status, 0) << unchecked.errors;
  EXPECT_NE(unchecked.output.find(R"("id":"malformed","index":2,"status":"ok")"),
            std::string::npos);
  EXPECT_EQ(unchecked.output.find("expectation"), std::string::npos);

  for (const auto *jobs : {"1", "3"}) {
    SCOPED_TRACE(jobs);
    const auto rejected =
        invoke({"--pack", path, "--check-expectations", "--status-json", "--jobs", jobs});
    EXPECT_EQ(rejected.status, 1);
    EXPECT_TRUE(rejected.output.empty());
    EXPECT_NE(rejected.errors.find(path + ":5: expected ':' immediately after expect-rows"),
              std::string::npos);
  }
}

TEST_F(NativeCliTest, PipedStatementsAndBindings) {
  const auto result = invoke({}, ".help\n"
                                 ".param title=blue;berry\n"
                                 ".param count=42\n"
                                 "/* start */ SELECT :title || ';pie' AS title,\n"
                                 "    :count + 1 AS total /* end */; SELECT 'second' AS label;\n"
                                 ".params\n"
                                 ".unset title\n"
                                 ".quit\n"
                                 "SELECT 'ignored';\n");
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty());
  EXPECT_NE(result.output.find("[FILE value] [TO value] [DEPTH n]"), std::string::npos);
  EXPECT_NE(result.output.find("TRACE PARAMETER 'name' IN 'greet' TO 'display';"),
            std::string::npos);
  EXPECT_NE(result.output.find("LOCATE value LINE n"), std::string::npos);
  EXPECT_NE(result.output.find(".reload"), std::string::npos);
  EXPECT_NE(result.output.find(".format tree|classic"), std::string::npos);
  EXPECT_NE(result.output.find("blue;berry;pie  43"), std::string::npos);
  EXPECT_NE(result.output.find("second"), std::string::npos);
  EXPECT_NE(result.output.find("title = blue;berry"), std::string::npos);
  EXPECT_EQ(result.output.find("ignored"), std::string::npos);
  EXPECT_EQ(result.output.find("sourcequery>"), std::string::npos);
}

TEST_F(NativeCliTest, NavigationWorksInOneShotAndPipedModes) {
  write_greetings();
  const auto single = invoke(
      {"--param", "name=greet", "--param", "path=compose.js", "-q", "CALLS FROM :name FILE :path"});
  EXPECT_EQ(single.status, 0) << single.errors;
  EXPECT_TRUE(single.errors.empty());
  EXPECT_NE(single.output.find("compose.js"), std::string::npos);
  EXPECT_NE(single.output.find("addSalutation"), std::string::npos);
  EXPECT_EQ(single.output.find("preview.js"), std::string::npos);

  const auto piped = invoke({}, ".param name=greet\n.param path=compose.js\n"
                                "CALLS FROM :name\n  FILE :path;\n");
  EXPECT_EQ(piped.status, 0) << piped.errors;
  EXPECT_TRUE(piped.errors.empty());
  EXPECT_EQ(piped.output, single.output);

  const auto help = invoke({}, ".help\n");
  EXPECT_NE(help.output.find("DEFINITIONS value [FILE value] [LIMIT n]"), std::string::npos);
  EXPECT_NE(help.output.find("CALLS TO value"), std::string::npos);
  EXPECT_NE(help.output.find("OVERVIEW"), std::string::npos);
}

TEST_F(NativeCliTest, DecodesScalarsAndPreservesTextBindings) {
  const auto result =
      invoke({"--param", "label=\"caf\\u00e9\\n\"", "--param", "amount=1.25e1", "--param",
              "enabled=true", "--param", "missing=null", "--param", "code=0042", "-q",
              "SELECT :label, :amount, :enabled, :missing, :code"});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_NE(result.output.find("café\\x0a"), std::string::npos);
  EXPECT_NE(result.output.find("12.5"), std::string::npos);
  EXPECT_NE(result.output.find("NULL"), std::string::npos);
  EXPECT_NE(result.output.find("0042"), std::string::npos);
  const auto invalid = invoke({"--param", "invalid name=value", "-q", "SELECT 1"});
  EXPECT_EQ(invalid.status, 2);
  EXPECT_NE(invalid.errors.find("NAME=VALUE"), std::string::npos);
}

TEST_F(NativeCliTest, MalformedInputDoesNotStopFollowingQueries) {
  std::string script = "SELECT\n\"";
  script += static_cast<char>(0xff);
  script += "\";\nSELECT missing FROM files;\nSELECT 42 AS answer;\n";
  const auto result = invoke({}, script);
  EXPECT_EQ(result.status, 1);
  EXPECT_NE(result.errors.find("valid UTF-8"), std::string::npos);
  EXPECT_NE(result.errors.find("missing"), std::string::npos);
  EXPECT_NE(result.output.find("42"), std::string::npos);
}

TEST_F(NativeCliTest, ExplainsWhenTheFirstRowExceedsTheResultSizeLimit) {
  const auto result =
      invoke({"-q", "SELECT zeroblob(3000000), zeroblob(3000000), zeroblob(3000000)"});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_EQ(result.errors, "No rows shown because the first row exceeds the result size limit.\n");
}

TEST_F(NativeCliTest, ReloadRescansTheRootAndPreservesBindings) {
  write("card.js", "function browse(label) { prepare(label); }\n");
  const std::string query = "TRACE PARAMETER :item IN 'browse' FILE :path;\n";
  InputWithEdit script(
      ".param item=label\n.param path=card.js\n" + query,
      [&] { write("card.js", "function browse(label) { publish(label); }\n"); },
      ".reload\n" + query + ".quit\n");
  std::istream input(&script);
  const auto result = invoke({}, input);

  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty());
  const auto first_callee = result.output.find("prepare");
  const auto reload = result.output.find("Index reloaded.");
  const auto second_callee = result.output.find("publish");
  ASSERT_NE(first_callee, std::string::npos);
  ASSERT_NE(reload, std::string::npos);
  ASSERT_NE(second_callee, std::string::npos);
  EXPECT_LT(first_callee, reload);
  EXPECT_LT(reload, second_callee);
}

TEST_F(NativeCliTest, FailedReloadKeepsThePreviousIndexAvailable) {
  write("card.js", "function browse(label) { prepare(label); }\n");
  const std::string query = "SELECT name FROM functions WHERE name = :caller;\n";
  InputWithEdit script(
      ".param caller=browse\n" + query,
      [&] {
        fs::remove(root_ / "card.js");
        fs::remove(root_);
      },
      ".reload\n" + query + ".quit\n");
  std::istream input(&script);
  const auto result = invoke({}, input);

  EXPECT_EQ(result.status, 1);
  EXPECT_NE(result.errors.find("could not reload index"), std::string::npos);
  EXPECT_EQ(result.output.find("Index reloaded."), std::string::npos);
  const auto before = result.output.find("\nbrowse\n");
  ASSERT_NE(before, std::string::npos);
  EXPECT_NE(result.output.find("\nbrowse\n", before + 1), std::string::npos);
}

TEST_F(NativeCliTest, LocateUsesTheBoundPathAndShowsArgumentsInTheShell) {
  write("card.js", "function browse(label) {\n  prepare(label);\n}\n");
  const auto result = invoke({}, ".param path=card.js\nLOCATE :path LINE 2;\n");
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_NE(result.output.find("argument_position"), std::string::npos);
  EXPECT_NE(result.output.find("card.js"), std::string::npos);
  EXPECT_NE(result.output.find("browse"), std::string::npos);
  EXPECT_NE(result.output.find("prepare"), std::string::npos);
  EXPECT_NE(result.output.find("label\n"), std::string::npos);
}

TEST_F(NativeCliTest, DiscoveryValidatesFilesAndSkipsGeneratedDirectoriesAndSymlinks) {
  write("first.c", "void show(void) {}\n");
  write("ui/render.JS", "function render() {}\n");
  write("target/generated.c", "void generated(void) {}\n");
  write("node_modules/generated.js", "function generated() {}\n");
  write("malformed\x1b.c", std::string(1, static_cast<char>(0xff)));
  write("large.c", "");
  fs::resize_file(root_ / "large.c", 4 * 1024 * 1024 + 1);
  fs::create_symlink(root_ / "first.c", root_ / "alias.c");
  fs::create_directory_symlink(root_ / "ui", root_ / "loop");

  const auto result = invoke({"-q", "SELECT path FROM files ORDER BY path"});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_NE(result.output.find("first.c\nui/render.JS\n"), std::string::npos);
  EXPECT_EQ(result.output.find("generated"), std::string::npos);
  EXPECT_EQ(result.output.find("alias.c"), std::string::npos);
  EXPECT_EQ(result.output.find("loop/"), std::string::npos);
  EXPECT_NE(result.errors.find("large.c: file exceeds 4 MiB"), std::string::npos);
  EXPECT_NE(result.errors.find("malformed\\x1b.c: source is not UTF-8"), std::string::npos);
  EXPECT_EQ(result.errors.find('\x1b'), std::string::npos);
}

TEST_F(NativeCliTest, FileSelectsOriginAndDepthShowsReceivingParametersAndBreadcrumbs) {
  write_greetings();
  const std::string trace = "TRACE PARAMETER 'name' IN 'greet' FILE :origin";
  const auto local = invoke({"--format", "classic", "--param", "origin=preview.js", "-q", trace});
  EXPECT_EQ(local.status, 0) << local.errors;
  EXPECT_NE(local.output.find("preview.js"), std::string::npos);
  EXPECT_NE(local.output.find("function_name"), std::string::npos);
  EXPECT_EQ(local.output.find("compose.js"), std::string::npos);
  EXPECT_EQ(local.output.find("Hop "), std::string::npos);

  const auto shallow =
      invoke({"--format", "classic", "--param", "origin=compose.js", "-q", trace + " DEPTH 1"});
  EXPECT_EQ(shallow.status, 0) << shallow.errors;
  EXPECT_NE(shallow.output.find("Hop 1  compose.js:4  greet(name)  [depth_limit]"),
            std::string::npos);
  EXPECT_NE(shallow.output.find("Target  salutation.js:2  addSalutation(person)"),
            std::string::npos);
  EXPECT_EQ(shallow.output.find("Hop 2"), std::string::npos);

  const auto filtered = invoke(
      {"--format", "classic", "--param", "origin=compose.js", "-q", trace + " TO 'frame' DEPTH 2"});
  EXPECT_EQ(filtered.status, 0) << filtered.errors;
  EXPECT_NE(filtered.output.find("Hop 2  salutation.js:4  addSalutation(person)  [terminal]"),
            std::string::npos);
  EXPECT_NE(filtered.output.find("Target  frame.js:1  frame(text)"), std::string::npos);
  EXPECT_NE(filtered.output.find("compose.js:4:10[argument 1] -> salutation.js:4:10[argument 1]"),
            std::string::npos);
  EXPECT_EQ(filtered.output.find("Hop 1"), std::string::npos);
  EXPECT_EQ(filtered.output.find("preview.js"), std::string::npos);
}

TEST_F(NativeCliTest, ReferenceWorksWithoutOpeningAnIndex) {
  const auto root = root_;
  root_ /= "absent";
  const auto one = invoke({"-q", "/* docs */ DaNgErOuS 'strcpy'; -- note"});
  root_ = root;
  ASSERT_EQ(one.status, 0) << one.errors;
  EXPECT_TRUE(one.errors.empty());
  EXPECT_NE(one.output.find("strcpy"), std::string::npos);
  const auto bound = invoke({"--param", "api=strcpy", "-q", "DANGEROUS :api"});
  ASSERT_EQ(bound.status, 0) << bound.errors;
  EXPECT_EQ(bound.output, one.output);
  const auto shell = invoke({}, ".param api=strcpy\nDANGEROUS\n :api;\n.quit\n");
  ASSERT_EQ(shell.status, 0) << shell.errors;
  EXPECT_EQ(shell.output, one.output);
}

TEST_F(NativeCliTest, ReferenceRequiresOneTextNameAndAllowsShellRecovery) {
  for (const auto *statement :
       {"DANGEROUS", "DANGEROUS strcpy", "DANGEROUS ''", "DANGEROUS '  '", "DANGEROUS :missing",
        "DANGEROUS :number", "DANGEROUS 'strcpy' extra", "DANGEROUS 'strcpy'; SELECT 1"}) {
    const auto result = invoke({"--param", "number=1", "-q", statement});
    EXPECT_EQ(result.status, 1) << statement;
    EXPECT_FALSE(result.errors.empty()) << statement;
    EXPECT_TRUE(result.output.empty()) << statement;
  }
  const auto shell = invoke({}, "DANGEROUS; SELECT 'still working';\n");
  EXPECT_EQ(shell.status, 1);
  EXPECT_NE(shell.errors.find("DANGEROUS"), std::string::npos);
  EXPECT_NE(shell.output.find("still working"), std::string::npos);
}

TEST_F(NativeCliTest, LocalAndMultiHopTracesDefaultToTrees) {
  write_greetings();
  const std::string trace = "TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js'";
  const auto local = invoke({"-q", trace});
  EXPECT_EQ(local.status, 0) << local.errors;
  EXPECT_NE(local.output.find("greet(name)"), std::string::npos);
  EXPECT_NE(local.output.find("└─"), std::string::npos);
  EXPECT_NE(local.output.find("recipient"), std::string::npos);
  EXPECT_EQ(local.output.find("function_name"), std::string::npos);

  const auto cross = invoke({"-q", trace + " DEPTH 2"});
  EXPECT_EQ(cross.status, 0) << cross.errors;
  EXPECT_NE(cross.output.find("addSalutation(person)"), std::string::npos);
  EXPECT_NE(cross.output.find("frame(text)"), std::string::npos);
  EXPECT_NE(cross.output.find("└─"), std::string::npos);
  EXPECT_EQ(cross.output.find("Hop 2"), std::string::npos);
}

TEST_F(NativeCliTest, FormatCommandChangesTracesAndKeepsSqlTables) {
  write_greetings();
  const std::string trace = "TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js' DEPTH 2;\n";
  const auto result = invoke({"--format=tree"}, ".format classic\n" + trace + ".format tree\n" +
                                                    trace + "SELECT 17 AS function_name;\n");
  EXPECT_EQ(result.status, 0) << result.errors;
  const auto classic_hop = result.output.find("Hop 2");
  const auto tree_branch = result.output.find("└─");
  ASSERT_NE(classic_hop, std::string::npos);
  ASSERT_NE(tree_branch, std::string::npos);
  EXPECT_LT(classic_hop, tree_branch);
  EXPECT_EQ(result.output.find("Hop 2", classic_hop + 1), std::string::npos);
  EXPECT_NE(result.output.find("function_name\n-------------\n17\n"), std::string::npos);

  const auto invalid = invoke({"--format", "unknown", "-q", trace});
  EXPECT_EQ(invalid.status, 2);
  EXPECT_NE(invalid.errors.find("expected TRACE format tree or classic"), std::string::npos);
}
} // namespace
