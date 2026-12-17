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

TEST_F(NativeCliTest, HelpDocumentsVersionAndQueryOptions) {
  const auto help = invoke({"--help"});
  EXPECT_EQ(help.status, 0);
  EXPECT_NE(help.output.find("--version"), std::string::npos);
  EXPECT_NE(help.output.find("--format tree|classic"), std::string::npos);
  EXPECT_NE(help.output.find("-p, --param NAME=VALUE"), std::string::npos);
  EXPECT_NE(help.output.find("-h, --help"), std::string::npos);
  EXPECT_NE(help.output.find("GRAPH CALLS LIMIT 100 JSON"), std::string::npos);

  const auto shell_help = invoke({}, ".help\n");
  EXPECT_EQ(shell_help.status, 0);
  EXPECT_NE(shell_help.output.find("GRAPH [FILES | FUNCTIONS [FILE value]"), std::string::npos);
  EXPECT_NE(shell_help.output.find("CALLS [(FROM|TO|AROUND) function_id [HOPS n]]"),
            std::string::npos);

  const auto version = invoke({"--version"});
  EXPECT_EQ(version.status, 0);
  EXPECT_EQ(version.output, "sourcequery 0.4\n");
  EXPECT_TRUE(version.errors.empty());
}

TEST_F(NativeCliTest, GraphJsonUsesTypedRowsAndEscapesPaths) {
  write("a\"\\\n雪.js", "function start() { missing(); }\n");
  write("b.js", "function next() {}\n");
  write("c.js", "function end() {}\n");

  const auto files = invoke({"-q", "/* page */ graph limit 1 json;"});
  ASSERT_EQ(files.status, 0) << files.errors;
  EXPECT_TRUE(files.errors.empty());
  EXPECT_EQ(files.output,
            R"({"rows":[{"file_id":1,"path":"a\"\\\u000a雪.js","language":"javascript",)"
            R"("functions":1,"calls":1,"has_errors":false}],"next_offset":1})" "\n");

  const auto calls = invoke({"-q", "GRAPH CALLS FROM 1 JSON"});
  ASSERT_EQ(calls.status, 0) << calls.errors;
  EXPECT_TRUE(calls.errors.empty());
  EXPECT_EQ(calls.output,
            R"({"rows":[{"caller_id":1,"target_id":null,"callee":"missing",)"
            R"("path":"a\"\\\u000a雪.js","line":1,"column":20,"status":"unresolved","hop":1}],)"
            R"("next_offset":null})" "\n");

  const auto shell = invoke({}, ".param page=1\nGRAPH FILES LIMIT 1 OFFSET :page JSON;\n"
                                "GRAPH FUNCTIONS FILE 'c.js' JSON;\n"
                                "GRAPH FILES LIMIT 1 OFFSET 3 JSON;\n");
  ASSERT_EQ(shell.status, 0) << shell.errors;
  EXPECT_TRUE(shell.errors.empty());
  EXPECT_EQ(shell.output,
            R"({"rows":[{"file_id":2,"path":"b.js","language":"javascript",)"
            R"("functions":1,"calls":0,"has_errors":false}],"next_offset":2})" "\n"
            R"({"rows":[{"function_id":3,"file_id":3,"path":"c.js","name":"end","line":1,)"
            R"("column":1}],"next_offset":null})" "\n"
            R"({"rows":[],"next_offset":null})" "\n");
}

TEST_F(NativeCliTest, GraphJsonBatchesKeepQueryOrderAndStatusOutputSeparate) {
  write("app.js", "function run() {}\n");
  write("graph.sql", "GRAPH FUNCTIONS FILE 'app.js' JSON;\nGRAPH CALLS JSON;\n");
  const auto pack = (root_ / "graph.sql").string();

  const auto files = invoke({"-q", "GRAPH FILES JSON"});
  const auto functions = invoke({"-q", "GRAPH FUNCTIONS FILE 'app.js' JSON"});
  ASSERT_EQ(files.status, 0) << files.errors;
  ASSERT_EQ(functions.status, 0) << functions.errors;
  const std::string no_calls = "{\"rows\":[],\"next_offset\":null}\n";
  const auto batch = invoke({"--jobs", "3", "--pack", pack, "-q", "GRAPH FILES JSON"});
  EXPECT_EQ(batch.status, 0) << batch.errors;
  EXPECT_TRUE(batch.errors.empty());
  EXPECT_EQ(batch.output, functions.output + no_calls + files.output);

  const auto failed = invoke({"--jobs", "2", "-q", "GRAPH CALLS FROM 100 JSON; -- missing",
                              "-q", "GRAPH CALLS JSON"});
  EXPECT_EQ(failed.status, 1);
  EXPECT_NE(failed.errors.find("error: Query 1:"), std::string::npos);
  EXPECT_EQ(failed.output, no_calls);

  const auto status = invoke({"--status-json", "-q", "GRAPH FILES JSON"});
  EXPECT_EQ(status.status, 0) << status.errors;
  EXPECT_TRUE(status.errors.empty());
  EXPECT_EQ(status.output,
            R"({"type":"coverage","indexed_files":1,"parse_error_files":0,)"
            R"("discovery_warnings":0,"complete":true})" "\n"
            R"({"type":"query","id":"query-1","index":1,"status":"ok","source":null,)"
            R"("line":null,"rows":1})" "\n");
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

TEST_F(NativeCliTest, InlineQueryParametersWorkBeforeAndAfterTheQueryOption) {
  const auto before = invoke({"--param", "query=SELECT :label AS value", "--query=:query",
                              "--param", "label=bound"});
  const auto after = invoke({"-q", ":statement", "--param", R"(statement="SELECT :label AS value")",
                             "--param", "label=bound"});
  EXPECT_EQ(before.status, 0) << before.errors;
  EXPECT_EQ(after.status, 0) << after.errors;
  EXPECT_EQ(before.output, "value\n-----\nbound\n");
  EXPECT_EQ(after.output, before.output);

  const auto binding = invoke({"-q", ":query", "--param", "query=SELECT :query AS value"});
  EXPECT_EQ(binding.status, 0) << binding.errors;
  EXPECT_NE(binding.output.find("SELECT :query AS value"), std::string::npos);
}

TEST_F(NativeCliTest, InlineQueryParametersUseNormalBuiltinAndStrictBatchDispatch) {
  write("card.js", "function browse(label) { return label; }\n");
  const auto builtin = invoke({"-q", ":overview", "--param", "overview=OVERVIEW"});
  EXPECT_EQ(builtin.status, 0) << builtin.errors;
  EXPECT_EQ(builtin.output, invoke({"-q", "OVERVIEW"}).output);

  const auto batch = invoke({"-q", ":overview", "-q", "SELECT 2", "-q", ":filtered", "--strict",
                             "--status-json", "--jobs", "2", "--param", "overview=OVERVIEW",
                             "--param", "filtered=SELECT path FROM files WHERE path=:path",
                             "--param", "path=other.js"});
  const auto direct = invoke({"-q", "OVERVIEW", "-q", "SELECT 2", "-q",
                              "SELECT path FROM files WHERE path=:path", "--strict",
                              "--status-json", "--jobs", "2", "--param", "path=other.js"});
  EXPECT_EQ(batch.status, 0) << batch.errors;
  EXPECT_EQ(batch.output, direct.output);
  EXPECT_EQ(batch.errors, direct.errors);
}

TEST_F(NativeCliTest, InlineQueryParametersRequireExplicitTextAndResolveOnce) {
  write("query.sq", "SELECT 42;\n");
  const auto missing = invoke({"-q", ":query"}, ".param query=SELECT 42\n");
  EXPECT_EQ(missing.status, 2);
  EXPECT_NE(missing.errors.find("missing --param query"), std::string::npos);
  EXPECT_TRUE(missing.output.empty());

  for (const std::string value : {"null", "42", "true"}) {
    const auto invalid = invoke({"-q", ":query", "--param", "query=" + value});
    EXPECT_EQ(invalid.status, 2);
    EXPECT_NE(invalid.errors.find("query parameter :query must be text"), std::string::npos);
    EXPECT_TRUE(invalid.output.empty());
  }

  for (const std::string value : {":other", ".help", "query.sq"}) {
    const auto invalid =
        invoke({"-q", ":query", "--param", "query=" + value, "--param", "other=SELECT 42"});
    EXPECT_EQ(invalid.status, 1);
    EXPECT_TRUE(invalid.output.empty());
  }

  const auto nul = invoke({"-q", ":query", "--param", R"(query="SELECT 42\u0000")"});
  EXPECT_EQ(nul.status, 1);
  EXPECT_NE(nul.errors.find("without NUL bytes"), std::string::npos);
  EXPECT_TRUE(nul.output.empty());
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
  EXPECT_NE(result.output.find("TRACE PARAMETER value [IN value] [FILE value] [TO value]"), std::string::npos);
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

  const auto overview = invoke({"-q", "OVERVIEW FILE 'compose.js'"});
  EXPECT_EQ(overview.status, 0) << overview.errors;
  EXPECT_NE(overview.output.find("compose.js"), std::string::npos);
  EXPECT_NE(overview.output.find("greet"), std::string::npos);
  EXPECT_NE(overview.output.find("(name)"), std::string::npos);
  EXPECT_EQ(overview.output.find("preview.js"), std::string::npos);

  const auto help = invoke({}, ".help\n");
  EXPECT_NE(help.output.find("DEFINITIONS value [FILE value] [LIMIT n]"), std::string::npos);
  EXPECT_NE(help.output.find("CALLS TO value"), std::string::npos);
  EXPECT_NE(help.output.find("OVERVIEW [LANGUAGE value] [FILE value] [LIMIT n [OFFSET n]]"),
            std::string::npos);
  EXPECT_NE(help.output.find("OVERVIEW SUMMARY"), std::string::npos);
}

TEST_F(NativeCliTest, OverviewPreservesLongSignaturesAndPaths) {
  const auto directory = std::string(125, 'd');
  const auto function = "translateUserMessage" + std::string(105, 'x') + "End";
  const std::string parameters =
      "(language, region, inputMessage, defaultLanguage, defaultText, savedTranslation, "
      "customDescription, optionalCode, fallbackName)";
  write(directory + "/before\xe2\x80\xae" "after.js",
        "function " + function + parameters + " { display(fallbackName); }\n");
  write("short.js", "function greet() {}\n");

  const auto overview = invoke({"-q", "OVERVIEW"});
  ASSERT_EQ(overview.status, 0) << overview.errors;
  EXPECT_NE(overview.output.find(directory + "/before\\u202eafter.js"), std::string::npos);
  EXPECT_NE(overview.output.find(function), std::string::npos);
  EXPECT_NE(overview.output.find(parameters + '\n'), std::string::npos);
  EXPECT_NE(overview.output.find("short.js"), std::string::npos);
  EXPECT_EQ(overview.output.find("…"), std::string::npos);

  const auto sql = invoke({"-q", "SELECT path, name FROM files JOIN functions ON file_id = files.id"});
  ASSERT_EQ(sql.status, 0) << sql.errors;
  EXPECT_NE(sql.output.find("…"), std::string::npos);
  EXPECT_EQ(sql.output.find(function), std::string::npos);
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

TEST_F(NativeCliTest, RepositoryRulesLabelOnlyTheSelectedTraceTree) {
  write("app.js", "import { preview } from './preview.js';\n"
                  "function greet(label) { preview(label); }\n");
  write("preview.js", "export function preview(label) { card(label); footer(label); }\n"
                      "function card(label) { return label; }\n"
                      "function footer(label) { return label; }\n");
  write("a/route.sq", "-- Labels are ordered by file, then declaration.\n"
                      "Rule 'branch' When HOP = 2 AND FANOUT >= 2 EMIT 'Two next steps';\n");
  write("z.sq", "RULE 'local' WHEN CROSSES_MODULE = FALSE AND STATUS = 'terminal' "
                "EMIT 'Same file';\n"
                "RULE 'handoff' WHEN CROSSES_MODULE = TRUE EMIT 'Across files';\n");
  write("build/ignored.sq", "RULE 'ignored' WHEN HOP >= 1 EMIT 'From the build folder';\n");
  std::error_code symlink_error;
  fs::create_symlink(root_ / "build/ignored.sq", root_ / "linked.sq", symlink_error);

  const std::string query = "TRACE PARAMETER 'label' IN 'greet'";
  const auto tree = invoke({"-q", query});
  EXPECT_EQ(tree.status, 0) << tree.errors;
  EXPECT_TRUE(tree.errors.empty());
  EXPECT_NE(tree.output.find("label [handoff] Across files"), std::string::npos);
  EXPECT_NE(tree.output.find("label [branch] Two next steps\n   │  label [local] Same file"),
            std::string::npos);
  EXPECT_EQ(tree.output.find("label [ignored]"), std::string::npos);

  const auto classic = invoke({"--format", "classic", "-q", query});
  EXPECT_EQ(classic.status, 0) << classic.errors;
  EXPECT_NE(classic.output.find("app.js:2:25 label [handoff] Across files"), std::string::npos);
  EXPECT_NE(classic.output.find("label [branch] Two next steps"), std::string::npos);

  const auto filtered = invoke({"-q", query + " TO 'card'"});
  EXPECT_EQ(filtered.status, 0) << filtered.errors;
  EXPECT_NE(filtered.output.find("label [local] Same file"), std::string::npos);
  EXPECT_EQ(filtered.output.find("label [branch]"), std::string::npos);
  EXPECT_EQ(filtered.output.find("label [handoff]"), std::string::npos);
}

TEST_F(NativeCliTest, TraceRuleSequencesFollowVisibleParents) {
  write("app.js", "import { process } from './route.js';\n"
                  "function build(title) { process(title); terminal(title); }\n"
                  "function terminal(label) { return label; }\n");
  write("route.js", "export function process(value) { const alias = value; decorate(alias); }\n"
                    "function decorate(label) { return wrap(label); }\n"
                    "function wrap(text) { return text; }\n");
  write("rules.sq",
        "RULE 'connected' WHEN BUILTIN = 'TRACE' AND PATH = 'app.js' AND CROSSES_MODULE = TRUE\n"
        "  THEN PATH = 'route.js' AND CALLEE = 'decorate'\n"
        "  THEN PATH = 'route.js' AND CALLEE = 'wrap' AND STATUS = 'terminal'\n"
        "  EMIT 'Open the wrapper';\n"
        "RULE 'shortcut' WHEN BUILTIN = 'TRACE' AND CROSSES_MODULE = TRUE\n"
        "  THEN STATUS = 'terminal' EMIT 'Skipped a handoff';\n");

  const std::string query = "TRACE PARAMETER 'title' IN 'build'";
  const auto result = invoke({"--strict", "--status-json", "-q", query,
                              "-q", query + " TO 'wrap'"});

  ASSERT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty());
  EXPECT_NE(result.output.find(
                R"("rows":4,"labels":[{"row":4,"path":"route.js","line":2,"column":35,"rule":"connected","message":"Open the wrapper"}])"),
            std::string::npos);
  EXPECT_NE(result.output.find(R"("rows":1})"), std::string::npos);
}

TEST_F(NativeCliTest, LifecycleRuleSequencesFollowEventParentsAndReload) {
  write("app.js", "import { process } from './route.js';\n"
                  "function build(title) { process(title); terminal(title); }\n"
                  "function terminal(label) { return label; }\n");
  write("route.js", "export function process(value) {\n"
                    "  const alias = value;\n"
                    "  return alias;\n"
                    "}\n");
  write("rules.sq",
        "RULE 'returned-value' WHEN BUILTIN = 'LIFECYCLE' AND KIND = 'assignment'\n"
        "  THEN KIND = 'return' AND PATH = 'route.js' EMIT 'Returns the alias';\n"
        "RULE 'wrong-branch' WHEN BUILTIN = 'LIFECYCLE' AND KIND = 'assignment'\n"
        "  THEN KIND = 'return' AND PATH = 'app.js' EMIT 'On another branch';\n");

  const std::string query = "LIFECYCLE FROM 'app.js' LINE 2 COLUMN 16 SYMBOL 'title'";
  const auto json = invoke({"--strict", "--status-json", "-q", query});
  ASSERT_EQ(json.status, 0) << json.errors;
  EXPECT_TRUE(json.errors.empty());
  EXPECT_NE(json.output.find(
                R"("labels":[{"row":8,"path":"route.js","line":3,"column":3,"rule":"returned-value","message":"Returns the alias"}])"),
            std::string::npos);

  InputWithEdit script(
      query + ";\n",
      [&] {
        write("rules.sq",
              "RULE 'caller-result' WHEN BUILTIN = 'LIFECYCLE' AND KIND = 'return'\n"
              "  AND PATH = 'route.js' THEN KIND = 'call_result' AND PATH = 'app.js'\n"
              "  EMIT 'Back in the caller';\n");
      },
      ".reload\n" + query + ";\n");
  std::istream input(&script);
  const auto result = invoke({}, input);

  ASSERT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty());
  const auto before = result.output.find("route.js:3:3 label [returned-value] Returns the alias");
  const auto reload = result.output.find("Index reloaded.");
  const auto after = result.output.find("app.js:2:25 label [caller-result] Back in the caller");
  ASSERT_NE(before, std::string::npos);
  ASSERT_NE(reload, std::string::npos);
  ASSERT_NE(after, std::string::npos);
  EXPECT_LT(before, reload);
  EXPECT_LT(reload, after);
  EXPECT_EQ(result.output.find("label [returned-value]", reload), std::string::npos);
  EXPECT_EQ(result.output.find("label [wrong-branch]"), std::string::npos);
}

TEST_F(NativeCliTest, InputRulesMatchScopedFormalParameterRows) {
  write("app.js", "import { show } from './layout.js';\n"
                  "function build(title) { const label = title; show(label); return title; }\n");
  write("preview.js", "function build(title) { show(title); }\n");
  write("layout.js", "export function show(item) { return item; }\n");
  write("rules.sq",
        "RULE 'title-field' WHEN INPUT = 'title' AND FUNCTION = 'build' AND PATH = 'app.js'\n"
        "  EMIT 'Title shown on the card';\n"
        "RULE 'layout-input' WHEN INPUT = '*' AND FUNCTION = 'show' AND PATH = 'layout.js'\n"
        "  EMIT 'Layout input';\n"
        "RULE 'wrong-path' WHEN INPUT = 'title' AND PATH = 'App.js' EMIT 'Path differs by case';\n"
        "RULE 'local-alias' WHEN INPUT = 'label' EMIT 'Alias name';\n");
  write("queries.sql", "TRACE PARAMETER 'title' IN 'build';\n"
                       "LOCATE ':title';\n"
                       "LOCATE 'app.js' LINE 2;\n"
                       "LIFECYCLE FROM 'app.js' LINE 2 COLUMN 16 SYMBOL 'title';\n");

  const auto result = invoke({"--strict", "--status-json", "--pack", (root_ / "queries.sql").string()});

  ASSERT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty());
  EXPECT_NE(result.output.find(
                R"("rows":2,"labels":[{"row":1,"path":"app.js","line":2,"column":46,"rule":"title-field","message":"Title shown on the card"}])"),
            std::string::npos);
  EXPECT_NE(result.output.find(
                R"("rows":4,"labels":[{"row":1,"path":"app.js","line":2,"column":39,"rule":"title-field","message":"Title shown on the card"},)"
                R"({"row":2,"path":"app.js","line":2,"column":51,"rule":"title-field","message":"Title shown on the card"},)"
                R"({"row":3,"path":"app.js","line":2,"column":66,"rule":"title-field","message":"Title shown on the card"}])"),
            std::string::npos);
  EXPECT_NE(result.output.find(R"("rows":1})"), std::string::npos);
  EXPECT_NE(result.output.find(
                R"("rows":7,"labels":[{"row":1,"path":"app.js","line":2,"column":16,"rule":"title-field","message":"Title shown on the card"},)"
                R"({"row":5,"path":"layout.js","line":1,"column":22,"rule":"layout-input","message":"Layout input"}])"),
            std::string::npos);
}

TEST_F(NativeCliTest, RepositoryRulesAnnotateNativeCommandsInPacksAndJson) {
  write("app.js", "function greet(label) { render(label); }\n");
  write("rules.sq",
        "RULE 'lifecycle' WHEN BUILTIN = 'LIFECYCLE' AND HOP = 0 EMIT 'Starting point';\n"
        "RULE 'locate' WHEN BUILTIN = 'LOCATE' AND FUNCTION = 'greet' EMIT 'Look here';\n"
        "RULE 'incoming' WHEN BUILTIN = 'CALLS TO' AND FUNCTION = 'greet' EMIT 'Caller';\n"
        "RULE 'outgoing' WHEN BUILTIN = 'CALLS FROM' AND CALLEE = 'render' EMIT 'Target';\n"
        "RULE 'definition' WHEN DEFINITION = 'greet' EMIT 'The entry point';\n"
        "RULE 'generic' WHEN FUNCTION = 'greet' AND CALLEE = 'render' EMIT 'Jump to source';\n"
        "RULE 'trace' WHEN BUILTIN = 'TRACE' AND STATUS = 'unresolved' EMIT 'End of route';\n");
  write("queries.sql", "LIFECYCLE FROM 'app.js' LINE 1 COLUMN 16 SYMBOL 'label';\n"
                       "LOCATE 'app.js' LINE 1;\n"
                       "CALLS TO 'render';\n"
                       "CALLS FROM 'greet';\n"
                       "DEFINITIONS 'greet';\n"
                       "TRACE PARAMETER 'label' IN 'greet';\n"
                       "SELECT 'greet' AS function_name, 'render' AS callee, 0 AS hop;\n");
  const auto pack = (root_ / "queries.sql").string();
  const auto result = invoke({"--pack", pack, "--jobs", "2", "--strict", "--status-json"});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty());
  EXPECT_NE(result.output.find("\"indexed_files\":1"), std::string::npos);
  for (const auto *rule : {"lifecycle", "locate", "incoming", "outgoing", "definition", "trace"}) {
    SCOPED_TRACE(rule);
    const auto marker = "\"rule\":\"" + std::string(rule) + '"';
    const auto match = result.output.find(marker);
    ASSERT_NE(match, std::string::npos);
    EXPECT_EQ(result.output.find(marker, match + 1), std::string::npos);
  }
  EXPECT_NE(result.output.find(R"("row":1,"path":"app.js","line":1,"column":1,"rule":"definition")"),
            std::string::npos);
  const auto sql = result.output.find(R"("id":"query-7")");
  ASSERT_NE(sql, std::string::npos);
  EXPECT_EQ(result.output.find(R"("labels")", sql), std::string::npos);
  const auto normal = invoke({"--pack", pack});
  EXPECT_EQ(normal.status, 0) << normal.errors;
  EXPECT_NE(normal.output.find("app.js:1:1 label [definition] The entry point"), std::string::npos);
  EXPECT_NE(normal.output.find("label [trace] End of route"), std::string::npos);
}

TEST_F(NativeCliTest, RuleDiagnosticsAndReloadKeepRepositoryQueriesUsable) {
  write("app.js", "function greet(label) { render(label); }\n");
  write("active.sq", "RULE 'before' WHEN DEFINITION = 'greet' EMIT 'Original';\n");
  write("broken.sq", "RULE 'partial' WHEN DEFINITION = 'greet' EMIT 'Discarded';\n"
                     "RULE 'invalid' WHEN UNKNOWN = 2 EMIT 'Invalid';\n");
  const auto ordinary = invoke({"-q", "DEFINITIONS 'greet'"});
  EXPECT_EQ(ordinary.status, 0);
  EXPECT_NE(ordinary.errors.find("warning: broken.sq:2:21:"), std::string::npos);
  EXPECT_NE(ordinary.output.find("label [before] Original"), std::string::npos);

  const auto strict = invoke({"--strict", "--status-json", "-q", "DEFINITIONS 'greet'"});
  EXPECT_EQ(strict.status, 1);
  EXPECT_NE(strict.errors.find("warning: broken.sq:2:21:"), std::string::npos);
  EXPECT_NE(strict.output.find(R"("discovery_warnings":1,"complete":false)"), std::string::npos);
  EXPECT_NE(strict.output.find(R"("status":"ok")"), std::string::npos);
  EXPECT_NE(strict.output.find(R"("rule":"before")"), std::string::npos);
  EXPECT_EQ(strict.output.find(R"("rule":"partial")"), std::string::npos);
  const std::string query = "DEFINITIONS :name;\n";
  InputWithEdit script(
      ".param name=greet\n" + query,
      [&] {
        fs::remove(root_ / "active.sq");
        write("new.sq", "RULE 'after' WHEN DEFINITION = 'greet' EMIT 'It''s new\x1b';\n");
      },
      ".reload\n" + query);
  std::istream input(&script);
  const auto result = invoke({}, input);

  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_NE(result.errors.find("warning: broken.sq:2:21:"), std::string::npos);
  EXPECT_EQ(result.output.find("label [partial]"), std::string::npos);
  const auto before = result.output.find("label [before] Original");
  const auto reload = result.output.find("Index reloaded.");
  const auto after = result.output.find("label [after] It's new\\x1b");
  ASSERT_NE(before, std::string::npos);
  ASSERT_NE(reload, std::string::npos);
  ASSERT_NE(after, std::string::npos);
  EXPECT_LT(before, reload);
  EXPECT_LT(reload, after);
  EXPECT_EQ(result.output.find("label [before]", before + 1), std::string::npos);
}

TEST_F(NativeCliTest, StrictIndexLoadsRulesAtTheEndOfLargeRuleFiles) {
  write("app.js", "function greet() {}\n");
  write("large.sq", "/*" + std::string(4 * 1024 * 1024, 'x') + "*/\n"
                    "RULE 'late' WHEN DEFINITION = 'greet' EMIT 'Rule at end of file';\n");
  const auto result = invoke({"--strict", "--status-json", "-q", "DEFINITIONS 'greet'"});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty()) << result.errors;
  EXPECT_NE(result.output.find(R"("rule":"late")"), std::string::npos);
}

TEST_F(NativeCliTest, RepeatedNavigationReflectsBindingsFormatAndReload) {
  write("card.js", "function start(label) { display(label); }\nfunction other() {}\n");
  const std::string query = "DEFINITIONS :name;\n";
  const auto bound = invoke({}, ".param name=start\n" + query + query + ".param name=other\n" +
                                    query + ".unset name\n" + query);
  EXPECT_EQ(bound.status, 1);
  EXPECT_NE(bound.errors.find("No value supplied for :name"), std::string::npos);
  const auto first = bound.output.find("start");
  ASSERT_NE(first, std::string::npos);
  EXPECT_NE(bound.output.find("start", first + 1), std::string::npos);
  EXPECT_NE(bound.output.find("other"), std::string::npos);

  const std::string trace = "TRACE PARAMETER 'label' IN 'start';\n";
  const auto tree = invoke({}, trace);
  const auto classic = invoke({"--format", "classic"}, trace);
  ASSERT_NE(tree.output, classic.output);
  const auto both = invoke({}, trace + trace + ".format classic\n" + trace);
  EXPECT_EQ(both.output, tree.output + tree.output + classic.output);

  InputWithEdit input(trace + trace, [&] { write("card.js", "function start(label) {}\n"); },
                      ".reload\n" + trace);
  std::istream edited(&input);
  const auto refreshed = invoke({}, edited);
  EXPECT_EQ(refreshed.output, tree.output + tree.output + "Index reloaded.\nNo matching hops.\n");
}

TEST_F(NativeCliTest, LargeShellResultsStreamUnchangedAndTruncationRepeats) {
  std::string source;
  for (int i = 0; i < 700; ++i) {
    source += "function renderLongComponentName" + std::to_string(i) + "(name) {}\n";
  }
  write("page.js", source);
  const auto single = invoke({"-q", "OVERVIEW"});
  ASSERT_GT(single.output.size(), 32U * 1024);
  const auto repeated = invoke({}, "OVERVIEW;\nOVERVIEW;\n");
  EXPECT_EQ(repeated.output, single.output + single.output);
  EXPECT_TRUE(repeated.errors.empty());
  write("more.js", source);
  const auto capped = invoke({}, "OVERVIEW;\n");
  ASSERT_FALSE(capped.errors.empty());
  const auto again = invoke({}, "OVERVIEW;\nOVERVIEW;\n");
  EXPECT_EQ(again.errors, capped.errors + capped.errors);
  EXPECT_EQ(again.output, capped.output + capped.output);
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
  fs::create_symlink(root_ / "first.c", root_ / "alias.c");
  fs::create_directory_symlink(root_ / "ui", root_ / "loop");

  const auto result = invoke({"-q", "SELECT path FROM files ORDER BY path"});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_NE(result.output.find("first.c\nui/render.JS\n"), std::string::npos);
  EXPECT_EQ(result.output.find("generated"), std::string::npos);
  EXPECT_EQ(result.output.find("alias.c"), std::string::npos);
  EXPECT_EQ(result.output.find("loop/"), std::string::npos);
  EXPECT_NE(result.errors.find("malformed\\x1b.c: source is not UTF-8"), std::string::npos);
  EXPECT_EQ(result.errors.find('\x1b'), std::string::npos);
}

TEST_F(NativeCliTest, StrictIndexIncludesDefinitionsAtTheEndOfLargeSources) {
  constexpr std::size_t old_limit = 4 * 1024 * 1024;
  const std::string tail = "\";\nfunction atThreshold() {}\n";
  const std::string prefix = "const padding = \"";
  write("threshold.js",
        prefix + std::string(old_limit - prefix.size() - tail.size(), 'x') + tail);
  write("large.js", prefix + std::string(old_limit, 'x') + "\";\nfunction aboveThreshold() {}\n");

  const auto result = invoke(
      {"--strict", "--status-json", "-q",
       "SELECT name FROM functions JOIN files ON file_id = files.id "
       "WHERE line = 2 AND ((path = 'threshold.js' AND name = 'atThreshold') "
       "OR (path = 'large.js' AND name = 'aboveThreshold'))"});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_TRUE(result.errors.empty()) << result.errors;
  EXPECT_NE(result.output.find(R"("indexed_files":2,"parse_error_files":0,)"
                               R"("discovery_warnings":0,"complete":true)"),
            std::string::npos);
  EXPECT_NE(result.output.find(R"("rows":2)"), std::string::npos);
}

TEST_F(NativeCliTest, FileSelectsOriginAndTraceShowsReceivingParametersAndBreadcrumbs) {
  write_greetings();
  const std::string trace = "TRACE PARAMETER 'name' IN 'greet' FILE :origin";
  const auto preview = invoke({"--format", "classic", "--param", "origin=preview.js", "-q", trace});
  EXPECT_EQ(preview.status, 0) << preview.errors;
  EXPECT_NE(preview.output.find("Hop 1  preview.js:"), std::string::npos);
  EXPECT_EQ(preview.output.find("compose.js"), std::string::npos);
  EXPECT_EQ(preview.output.find("Hop 2"), std::string::npos);

  const auto compose = invoke({"--format", "classic", "--param", "origin=compose.js", "-q", trace});
  EXPECT_EQ(compose.status, 0) << compose.errors;
  EXPECT_NE(compose.output.find("Hop 1  compose.js:4  greet(name)  [resolved]"), std::string::npos);
  EXPECT_NE(compose.output.find("Target  salutation.js:2  addSalutation(person)"), std::string::npos);
  EXPECT_NE(compose.output.find("Hop 2"), std::string::npos);

  const auto filtered = invoke(
      {"--format", "classic", "--param", "origin=compose.js", "-q", trace + " TO 'frame'"});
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

TEST_F(NativeCliTest, TraceDefaultsToTree) {
  write_greetings();
  const std::string trace = "TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js'";
  const auto result = invoke({"-q", trace});
  EXPECT_EQ(result.status, 0) << result.errors;
  EXPECT_NE(result.output.find("greet(name)"), std::string::npos);
  EXPECT_NE(result.output.find("addSalutation(person)"), std::string::npos);
  EXPECT_NE(result.output.find("frame(text)"), std::string::npos);
  EXPECT_NE(result.output.find("└─"), std::string::npos);
  EXPECT_NE(result.output.find("recipient"), std::string::npos);
  EXPECT_EQ(result.output.find("Hop 2"), std::string::npos);
  EXPECT_EQ(result.output.find("function_name"), std::string::npos);
}

TEST_F(NativeCliTest, FormatCommandChangesTracesAndKeepsSqlTables) {
  write_greetings();
  const std::string trace = "TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js';\n";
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
