#include "cli.hpp"
#include "pack.hpp"
#include "sql.hpp"
#include "tree.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace sq {
namespace {
constexpr auto usage =
    R"(Usage: sourcequery [PATH] [-q SQL ...] [--pack FILE] [--jobs N] [--strict] [--status-json]
                   [--check-expectations] [--param NAME=VALUE ...] [--format tree|classic]

Query a local source directory. PATH defaults to the current directory.
  -q, --query SQL       Add one statement (repeatable)
  --pack FILE           Add statements from a query script
  --jobs N              Run up to N queries in parallel (1–8, default: 1)
  --strict              Fail a batch on incomplete indexing or truncated results
  --check-expectations  Check -- expect-rows: N comments in query packs
  --status-json         Write coverage and ordered query statuses as JSON lines
  -p, --param NAME=VALUE
                        Bind a named value (repeatable)
  --format tree|classic
                        Set TRACE output (default: tree)
  --help                Show this help
  --version             Show the program version

Try -q "OVERVIEW" to summarize the index, or use .help in the shell.
A leading -h ADDRESS or -p NUMBER selects the legacy server settings.
Use --help for the shell and --param NAME=VALUE for named bindings.
Look up an API offline with -q "DANGEROUS 'strcpy'".
)";
constexpr auto shell_help = R"(End each statement with a semicolon.

DEFINITIONS value [FILE value] [LIMIT n]
CALLS TO value [FILE value] [LIMIT n]
CALLS FROM value [FILE value] [LIMIT n]
OVERVIEW
Find exact function names or call expressions, or summarize the index by language.
FILE selects the exact index-relative path of the definition or call site.
Try CALLS TO 'display';

TRACE PARAMETER value [IN value] [FILE value] [TO value] [DEPTH n] [LIMIT n]
Use single-quoted strings or :NAME bindings for values.
FILE selects the exact index-relative origin path.
DEPTH 1–16 follows resolved call hops. The local call is hop 1.
With examples/greetings open, run
  TRACE PARAMETER 'name' IN 'greet' TO 'display';
With examples/forwarding open, run
  TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js' DEPTH 2;

LIFECYCLE FROM path LINE n COLUMN n [SYMBOL value]
          [TO path LINE n COLUMN n [SYMBOL value]] [DEPTH n]
Use one-based UTF-8 byte positions. Omit TO to inspect all observed branches.
DEPTH accepts 1–64 steps and defaults to 32.

Additional commands
LOCATE value LINE n
Find functions containing a positive source line and arguments of calls starting there.
Use an exact index-relative path, for example LOCATE 'py/greetings.py' LINE 7;

DANGEROUS value
Look up migration guidance for one API by exact name, e.g. DANGEROUS 'strcpy';

.schema               Show the tables and columns
.reload               Rebuild the index and keep bindings
.format tree|classic  Set TRACE output (default: tree)
.param NAME=VALUE     Bind a value to :NAME
.params               List current bindings
.unset NAME           Remove a binding
.help                 Show this help
.quit                 Exit the shell
)";
constexpr std::string_view whitespace = " \t\n\r\f\v";

struct Rune {
  char32_t code;
  std::size_t size;
};

Rune utf8_at(std::string_view text, std::size_t index) {
  const auto lead = static_cast<unsigned char>(text[index]);
  if (lead < 0x80) {
    return {lead, 1};
  }
  std::size_t size = 4;
  if (lead < 0xe0) {
    size = 2;
  } else if (lead < 0xf0) {
    size = 3;
  }
  if (lead < 0xc2 || lead > 0xf4 || size > text.size() - index) {
    return {};
  }
  auto code = static_cast<char32_t>(lead & (0x7f >> size));
  for (std::size_t i = 1; i < size; ++i) {
    const auto byte = static_cast<unsigned char>(text[index + i]);
    if ((byte & 0xc0) != 0x80) {
      return {};
    }
    code = (code << 6) | (byte & 0x3f);
  }
  if ((size == 3 && code < 0x800) || (size == 4 && code < 0x10000) ||
      (code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) {
    return {};
  }
  return {code, size};
}

bool is_terminal_control(char32_t code) {
  return code < 0x20 || (code >= 0x7f && code <= 0x9f) || code == 0x061c || code == 0x200e ||
         code == 0x200f || (code >= 0x2028 && code <= 0x202e) || (code >= 0x2066 && code <= 0x2069);
}

std::string escaped_code(char32_t code) {
  constexpr std::string_view digits = "0123456789abcdef";
  std::string escaped = code <= 0xff ? "\\x00" : "\\u0000";
  for (auto index = escaped.size(); index > 2 && code != 0; --index) {
    escaped[index - 1] = digits[code & 0xf];
    code >>= 4;
  }
  return escaped;
}

std::string_view trim(std::string_view text) {
  const auto first = text.find_first_not_of(whitespace);
  return first == std::string_view::npos
             ? std::string_view{}
             : text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

bool ascii_digit(char ch) { return ch >= '0' && ch <= '9'; }

bool name_start(char ch) {
  return ch == '_' || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

bool parameter_name(std::string_view name) {
  return !name.empty() && name_start(name.front()) &&
         std::all_of(name.begin() + 1, name.end(),
                     [](char ch) { return name_start(ch) || ascii_digit(ch); });
}

void append_utf8(std::string &text, char32_t code) {
  if (code <= 0x7f) {
    text += static_cast<char>(code);
    return;
  }
  if (code <= 0x7ff) {
    text += static_cast<char>(0xc0 | (code >> 6));
  } else if (code <= 0xffff) {
    text += static_cast<char>(0xe0 | (code >> 12));
  } else {
    text += static_cast<char>(0xf0 | (code >> 18));
    text += static_cast<char>(0x80 | ((code >> 12) & 0x3f));
  }
  if (code > 0x7ff) {
    text += static_cast<char>(0x80 | ((code >> 6) & 0x3f));
  }
  text += static_cast<char>(0x80 | (code & 0x3f));
}

char32_t read_hex_escape(std::string_view text, std::size_t &index) {
  if (text.size() - index < 4) {
    throw std::invalid_argument("expected four hexadecimal digits after \\u");
  }
  unsigned value = 0;
  const auto *first = text.data() + index;
  auto parsed = std::from_chars(first, first + 4, value, 16);
  if (parsed.ec != std::errc{} || parsed.ptr != first + 4) {
    throw std::invalid_argument("expected four hexadecimal digits after \\u");
  }
  index += 4;
  return value;
}

std::string read_quoted(std::string_view text) {
  std::string result;
  for (std::size_t i = 1; i < text.size();) {
    const char ch = text[i++];
    if (ch == '"' && i == text.size()) {
      return result;
    }
    if (ch == '"' || static_cast<unsigned char>(ch) < 0x20) {
      break;
    }
    if (ch != '\\') {
      result += ch;
      continue;
    }
    if (i == text.size()) {
      break;
    }
    const char escape = text[i++];
    switch (escape) {
    case '"':
    case '\\':
    case '/':
      result += escape;
      break;
    case 'b':
      result += '\b';
      break;
    case 'f':
      result += '\f';
      break;
    case 'n':
      result += '\n';
      break;
    case 'r':
      result += '\r';
      break;
    case 't':
      result += '\t';
      break;
    case 'u': {
      auto code = read_hex_escape(text, i);
      if (code >= 0xd800 && code <= 0xdbff && text.substr(i, 2) == "\\u") {
        i += 2;
        const auto low = read_hex_escape(text, i);
        if (low >= 0xdc00 && low <= 0xdfff) {
          code = 0x10000 + ((code - 0xd800) << 10) + low - 0xdc00;
        }
      }
      if (code >= 0xd800 && code <= 0xdfff) {
        throw std::invalid_argument("quoted value contains an invalid Unicode surrogate");
      }
      append_utf8(result, code);
      break;
    }
    default:
      throw std::invalid_argument("invalid escape in quoted value");
    }
  }
  throw std::invalid_argument("expected a complete JSON-quoted value");
}

bool json_number(std::string_view text) {
  std::size_t i = !text.empty() && text.front() == '-' ? 1 : 0;
  const auto digits = [&] {
    const auto start = i;
    while (i < text.size() && ascii_digit(text[i])) {
      ++i;
    }
    return i != start;
  };
  if (i < text.size() && text[i] == '0') {
    ++i;
  } else if (!digits()) {
    return false;
  }
  if (i < text.size() && text[i] == '.') {
    ++i;
    if (!digits()) {
      return false;
    }
  }
  if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
    ++i;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
      ++i;
    }
    if (!digits()) {
      return false;
    }
  }
  return i == text.size();
}

Value parameter_value(std::string_view raw) {
  if (!detail::valid_utf8(raw)) {
    throw std::invalid_argument("parameter values must be valid UTF-8");
  }
  const auto value = trim(raw);
  if (value == "null") {
    return std::monostate{};
  }
  if (value == "true" || value == "false") {
    return static_cast<std::int64_t>(value == "true");
  }
  if (!value.empty() && value.front() == '"') {
    return read_quoted(value);
  }
  if (!value.empty() && (value.front() == '[' || value.front() == '{')) {
    throw std::invalid_argument("expected a scalar parameter value");
  }
  if (!json_number(value)) {
    return std::string(raw);
  }
  if (value.find_first_of(".eE") == std::string_view::npos) {
    std::int64_t number{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
    if (parsed.ec != std::errc{}) {
      throw std::invalid_argument("parameter value is outside SQLite's integer range");
    }
    return number;
  }
  const double number = std::strtod(std::string(value).c_str(), nullptr);
  if (!std::isfinite(number)) {
    throw std::invalid_argument("parameter value must be finite");
  }
  return number;
}

void bind(Bindings &bindings, std::string_view assignment) {
  const auto equals = assignment.find('=');
  const auto name = assignment.substr(0, equals);
  if (equals == std::string_view::npos || !parameter_name(name)) {
    throw std::invalid_argument("expected NAME=VALUE with a valid parameter name");
  }
  bindings.insert_or_assign(std::string(name), parameter_value(assignment.substr(equals + 1)));
}

enum class TraceFormat : std::uint8_t { tree, classic };

TraceFormat parse_format(std::string_view value) {
  if (value == "tree") {
    return TraceFormat::tree;
  }
  if (value == "classic") {
    return TraceFormat::classic;
  }
  throw std::invalid_argument("expected TRACE format tree or classic");
}

std::size_t parse_jobs(std::string_view value) {
  std::size_t jobs = 0;
  const auto parsed = std::from_chars(value.data(), value.data() + value.size(), jobs);
  if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || jobs == 0 ||
      jobs > max_pack_jobs) {
    throw std::invalid_argument("jobs must be between 1 and 8");
  }
  return jobs;
}

struct QueryInput {
  std::string_view value;
  bool pack_file;
};

struct Options {
  std::filesystem::path path{"."};
  std::vector<QueryInput> queries;
  Bindings bindings;
  TraceFormat format = TraceFormat::tree;
  std::optional<std::size_t> jobs;
  bool strict = false;
  bool check_expectations = false;
  bool status_json = false;
  bool help = false;
  bool version = false;
};

Options parse_options(int argc, char **argv) {
  constexpr std::array<std::pair<std::string_view, bool Options::*>, 3> toggles{{
      {"--strict", &Options::strict},
      {"--status-json", &Options::status_json},
      {"--check-expectations", &Options::check_expectations},
  }};
  Options options;
  bool has_path = false;
  bool flags = true;
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument(argv[i]);
    if (flags && argument == "--") {
      flags = false;
      continue;
    }
    if (flags && !argument.empty() && argument.front() == '-') {
      const auto equals = argument.find('=');
      const auto name = argument.substr(0, equals);
      if (argument == "--help" || argument == "-h") {
        options.help = true;
        return options;
      }
      if (argument == "--version") {
        options.version = true;
        return options;
      }
      const auto *const toggle_end = toggles.data() + toggles.size();
      const auto *const toggle =
          std::find_if(toggles.data(), toggle_end,
                       [argument](const auto &entry) { return entry.first == argument; });
      if (toggle != toggle_end) {
        options.*(toggle->second) = true;
        continue;
      }
      const bool query = name == "-q" || name == "--query";
      const bool pack = name == "--pack";
      const bool format = name == "--format";
      const bool jobs = name == "--jobs";
      if (!query && !pack && !format && !jobs && name != "-p" && name != "--param") {
        throw std::invalid_argument("unknown option: " + std::string(name));
      }
      if (equals == std::string_view::npos && i + 1 == argc) {
        throw std::invalid_argument("missing value for " + std::string(name));
      }
      const std::string_view value = equals == std::string_view::npos ? std::string_view(argv[++i])
                                                                      : argument.substr(equals + 1);
      if (query || pack) {
        options.queries.push_back({value, pack});
      } else if (format) {
        options.format = parse_format(value);
      } else if (jobs) {
        options.jobs = parse_jobs(value);
      } else {
        bind(options.bindings, value);
      }
    } else {
      if (has_path) {
        throw std::invalid_argument("expected one index root");
      }
      options.path = argument;
      has_path = true;
    }
  }
  if (options.queries.empty() && (options.jobs || options.strict || options.status_json)) {
    throw std::invalid_argument("--jobs, --strict and --status-json require -q or --pack");
  }
  if (options.check_expectations &&
      std::none_of(options.queries.begin(), options.queries.end(),
                   [](const QueryInput &input) { return input.pack_file; })) {
    throw std::invalid_argument("--check-expectations requires --pack");
  }
  return options;
}

std::vector<PackQuery> expand_queries(const std::vector<QueryInput> &inputs,
                                      bool check_expectations) {
  std::vector<PackQuery> queries;
  for (const auto &input : inputs) {
    if (input.pack_file) {
      auto statements = read_query_pack(std::filesystem::path(input.value), check_expectations);
      if (statements.size() > max_pack_queries - queries.size()) {
        throw std::invalid_argument("query batch exceeds 256 statements");
      }
      for (auto &statement : statements) {
        queries.push_back(std::move(statement));
      }
    } else {
      if (queries.size() == max_pack_queries) {
        throw std::invalid_argument("query batch exceeds 256 statements");
      }
      queries.push_back({std::string(input.value), {}, 0, {}});
    }
  }
  if (check_expectations) {
    require_pack_expectations(queries);
  }
  return queries;
}

std::string display_cell(const Value &value) {
  if (const auto *text = std::get_if<std::string>(&value)) {
    return detail::display_text(*text);
  }
  if (const auto *integer = std::get_if<std::int64_t>(&value)) {
    return std::to_string(*integer);
  }
  if (const auto *number = std::get_if<double>(&value)) {
    std::array<char, 64> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), *number);
    return {buffer.data(), result.ptr};
  }
  if (const auto *blob = std::get_if<Blob>(&value)) {
    constexpr std::string_view digits = "0123456789abcdef";
    constexpr std::size_t byte_limit = 58;
    std::string text = "X'";
    for (std::size_t i = 0; i < std::min(blob->size(), byte_limit); ++i) {
      const auto byte = (*blob)[i];
      text += digits[byte >> 4];
      text += digits[byte & 0xf];
    }
    return text + (blob->size() > byte_limit ? "…'" : "'");
  }
  return "NULL";
}

std::size_t display_width(std::string_view cell) {
  return static_cast<std::size_t>(
      std::count_if(cell.begin(), cell.end(), [](unsigned char c) { return (c & 0xc0) != 0x80; }));
}

void print_table(std::ostream &output, const Result &result) {
  if (result.columns.empty()) {
    return;
  }
  std::vector<Names> display(1);
  for (const auto &column : result.columns) {
    display.front().push_back(detail::display_text(column));
  }
  for (const auto &row : result.rows) {
    auto &cells = display.emplace_back();
    for (const auto &value : row) {
      cells.push_back(display_cell(value));
    }
  }
  std::vector<std::size_t> widths(result.columns.size());
  for (const auto &row : display) {
    for (std::size_t col = 0; col < row.size(); ++col) {
      widths[col] = std::max(widths[col], display_width(row[col]));
    }
  }
  const auto write_row = [&](const Names &row) {
    for (std::size_t col = 0; col < row.size(); ++col) {
      output << row[col];
      if (col + 1 != row.size()) {
        output << std::string(widths[col] - display_width(row[col]) + 2, ' ');
      }
    }
    output << '\n';
  };
  write_row(display.front());
  Names ruler;
  for (const auto width : widths) {
    ruler.emplace_back(width, '-');
  }
  write_row(ruler);
  for (std::size_t i = 1; i < display.size(); ++i) {
    write_row(display[i]);
  }
}

void print_breadcrumbs(std::ostream &output, std::string_view breadcrumbs) {
  const auto text = detail::display_text(breadcrumbs, std::numeric_limits<std::size_t>::max());
  output << "  Breadcrumbs  ";
  if (display_width(text) <= 85) {
    output << text << '\n';
    return;
  }
  std::size_t start = 0;
  for (auto end = text.find(" -> "); end != std::string::npos; end = text.find(" -> ", start)) {
    output << std::string_view(text).substr(start, end - start) << "\n               -> ";
    start = end + 4;
  }
  output << std::string_view(text).substr(start) << '\n';
}

void print_hops(std::ostream &output, const Result &result) {
  for (const auto &row : result.rows) {
    const auto field = [&](std::string_view name) -> const Value & {
      const auto found = std::find(result.columns.begin(), result.columns.end(), name);
      return row.at(static_cast<std::size_t>(found - result.columns.begin()));
    };
    const auto cell = [&](std::string_view name) { return display_cell(field(name)); };
    output << "Hop " << cell("hop") << "  " << cell("path") << ':' << cell("call_line") << "  "
           << cell("function_name") << '(' << cell("parameter") << ")  [" << cell("status") << "]\n"
           << "  Call  " << cell("callee") << "  argument " << cell("argument_position") << " = "
           << cell("argument") << '\n';
    if (const auto *via = std::get_if<std::string>(&field("via"));
        via != nullptr && !via->empty()) {
      output << "  Via  " << cell("via") << '\n';
    }
    if (!std::holds_alternative<std::monostate>(field("target_path"))) {
      output << "  Target  " << cell("target_path") << ':' << cell("target_line") << "  "
             << cell("target_function") << '(' << cell("target_parameter") << ")\n";
    }
    output << "  Origin  " << cell("origin_path") << ':' << cell("origin_line") << "  "
           << cell("origin_function") << '(' << cell("origin_parameter") << ")\n";
    print_breadcrumbs(output, std::get<std::string>(field("breadcrumbs")));
    output << '\n';
  }
  if (result.rows.empty() && !result.truncated) {
    output << "No matching hops.\n";
  }
}

void print_truncation(std::ostream &errors, const Result &result, std::string_view label) {
  if (result.truncated) {
    if (!label.empty()) {
      errors << label << ": ";
    }
    if (result.rows.empty()) {
      errors << "No rows shown because the first row exceeds the result size limit.\n";
    } else {
      errors << "Showing the first " << result.rows.size() << " rows.\n";
    }
  }
}

void print_result(std::ostream &output, std::ostream &errors, const Result &result,
                  TraceFormat format, std::string_view label = {}) {
  if (result.trace && format == TraceFormat::tree) {
    print_tree(output, result);
  } else if (result.cross_trace) {
    print_hops(output, result);
  } else {
    print_table(output, result);
  }
  print_truncation(errors, result, label);
}

std::string json_string(std::string_view text) {
  constexpr std::string_view hex = "0123456789abcdef";
  const auto valid_text = detail::valid_utf8(text)
                              ? std::string(text)
                              : detail::display_text(text, std::numeric_limits<std::size_t>::max());
  std::string quoted = "\"";
  for (const unsigned char byte : valid_text) {
    if (byte == '"' || byte == '\\') {
      quoted += '\\';
      quoted += static_cast<char>(byte);
    } else if (byte < 0x20) {
      quoted += "\\u00";
      quoted += hex[byte >> 4];
      quoted += hex[byte & 0xf];
    } else {
      quoted += static_cast<char>(byte);
    }
  }
  return quoted + '"';
}

void print_status_json(std::ostream &output, std::size_t index, const PackQuery &query,
                       const PackOutcome &outcome,
                       const std::optional<PackExpectation> &expectation) {
  output << R"({"type":"query","id":)" << json_string(pack_query_id(query, index)) << R"(,"index":)"
         << index + 1 << R"(,"status":)" << json_string(pack_status_name(pack_status(outcome)));
  if (query.source.empty()) {
    output << R"(,"source":null,"line":null)";
  } else {
    output << R"(,"source":)" << json_string(query.source) << R"(,"line":)" << query.line;
  }
  if (const auto *result = std::get_if<Result>(&outcome)) {
    output << R"(,"rows":)" << result->rows.size();
  } else {
    output << R"(,"rows":null,"error":)" << json_string(std::get<std::string>(outcome));
  }
  if (expectation.has_value()) {
    output << R"(,"expectation":{"status":)"
           << json_string(pack_expectation_status_name(expectation->status))
           << R"(,"expected_rows":)" << expectation->expected_rows << R"(,"actual_rows":)";
    if (expectation->actual_rows.has_value()) {
      output << *expectation->actual_rows;
    } else {
      output << "null";
    }
    if (!expectation->reason.empty()) {
      output << R"(,"reason":)" << json_string(expectation->reason);
    }
    output << '}';
  }
  output << "}\n" << std::flush;
}

std::string query_label(std::size_t index, const PackQuery &query) {
  auto label = "Query " + std::to_string(index + 1);
  if (!query.id.empty()) {
    label += " [" + query.id + ']';
  }
  if (!query.source.empty()) {
    label +=
        " (" + detail::display_text(query.source, 200) + ':' + std::to_string(query.line) + ')';
  }
  return label;
}

void print_pack_outcome(std::ostream &output, std::ostream &errors, const Options &options,
                        std::size_t index, const PackQuery &query, const PackOutcome &outcome,
                        const std::optional<PackExpectation> &expectation) {
  const auto label = query_label(index, query);
  const auto *result = std::get_if<Result>(&outcome);
  if (options.status_json) {
    print_status_json(output, index, query, outcome, expectation);
    if (result != nullptr) {
      print_truncation(errors, *result, label);
    }
  } else {
    if (index != 0) {
      output << '\n';
    }
    output << "== " << label << " ==\n";
    if (result != nullptr) {
      print_result(output, errors, *result, options.format, label);
      output << "Status: " << pack_status_name(pack_status(outcome)) << " (" << result->rows.size()
             << " rows)\n";
    } else {
      output << "Status: error\n" << std::flush;
    }
  }
  if (result == nullptr) {
    errors << "error: " << label << ": "
           << detail::display_text(std::get<std::string>(outcome), 300) << '\n';
  }
  if (expectation.has_value()) {
    if (expectation->status != PackExpectationStatus::passed) {
      errors << "error: " << label << ": " << pack_expectation_message(*expectation) << '\n';
    } else if (!options.status_json) {
      output << pack_expectation_message(*expectation) << '\n';
    }
  }
}

int print_query_pack(QueryEngine &engine, const Options &options,
                     const std::vector<PackQuery> &queries, const PackCoverage &coverage,
                     std::ostream &output, std::ostream &errors) {
  const bool complete = pack_coverage_complete(coverage);
  if (options.status_json) {
    output << R"({"type":"coverage","indexed_files":)" << coverage.indexed_files
           << R"(,"parse_error_files":)" << coverage.parse_error_files
           << R"(,"discovery_warnings":)" << coverage.discovery_warnings << R"(,"complete":)"
           << (complete ? "true" : "false") << "}\n";
  }
  bool failed = options.strict && !complete;
  if (failed) {
    errors << "error: incomplete index (";
    if (coverage.indexed_files == 0) {
      errors << "no indexed source files, ";
    }
    errors << coverage.parse_error_files << " files with parse errors, "
           << coverage.discovery_warnings << " discovery warnings)\n";
  }
  run_query_pack(engine, options.bindings, queries, options.jobs.value_or(1),
                 [&](std::size_t index, const PackQuery &query, const PackOutcome &outcome) {
                   const auto expectation = pack_expectation(query, outcome, coverage);
                   print_pack_outcome(output, errors, options, index, query, outcome, expectation);
                   const auto status = pack_status(outcome);
                   failed = failed || status == PackStatus::error ||
                            (options.strict && status == PackStatus::truncated) ||
                            (expectation.has_value() &&
                             expectation->status != PackExpectationStatus::passed);
                 });
  return failed ? 1 : 0;
}

int query_pack(const std::filesystem::path &root, const Options &options,
               const std::vector<PackQuery> &queries, std::ostream &output, std::ostream &errors) {
  std::unique_ptr<QueryEngine> engine;
  PackCoverage coverage;
  {
    std::ostringstream discovery;
    auto files = discover(root, discovery);
    const auto warnings = discovery.str();
    errors << warnings;
    coverage = pack_coverage(
        files, static_cast<std::size_t>(std::count(warnings.begin(), warnings.end(), '\n')));
    engine = std::make_unique<QueryEngine>(std::move(files));
  }
  return print_query_pack(*engine, options, queries, coverage, output, errors);
}

bool empty_sql(std::string_view text) {
  while (!text.empty()) {
    const auto meaningful = text.find_first_not_of(" \t\r\n\f\v;");
    if (meaningful == std::string_view::npos) {
      return true;
    }
    text.remove_prefix(meaningful);
    const bool comment = text.substr(0, 2) == "--";
    if (!comment && text.substr(0, 2) != "/*") {
      return false;
    }
    const auto end = comment ? text.find('\n') : text.find("*/", 2);
    if (end == std::string_view::npos) {
      return comment;
    }
    text.remove_prefix(end + (comment ? 1 : 2));
  }
  return true;
}

bool handle_command(Bindings &bindings, TraceFormat &format, std::string_view line,
                    std::ostream &output) {
  const auto separator = line.find_first_of(whitespace);
  const auto command = line.substr(0, separator);
  const auto arguments =
      separator == std::string_view::npos ? std::string_view{} : trim(line.substr(separator));
  if (command == ".quit" && arguments.empty()) {
    return true;
  }
  if (command == ".schema" && arguments.empty()) {
    output << QueryEngine::schema() << '\n';
  } else if (command == ".help" && arguments.empty()) {
    output << shell_help;
  } else if (command == ".format") {
    format = parse_format(arguments);
  } else if (command == ".param") {
    bind(bindings, arguments);
  } else if (command == ".params" && arguments.empty()) {
    if (bindings.empty()) {
      output << "No bindings.\n";
    }
    for (const auto &[name, value] : bindings) {
      output << name << " = " << display_cell(value) << '\n';
    }
  } else if (command == ".unset" && parameter_name(arguments)) {
    bindings.erase(std::string(arguments));
  } else {
    throw std::invalid_argument("unknown or malformed shell command. Enter .help for commands.");
  }
  return false;
}

int shell(std::unique_ptr<QueryEngine> engine, const std::filesystem::path &root,
          Bindings &bindings, TraceFormat format, std::istream &input, std::ostream &output,
          std::ostream &errors, bool interactive) {
  bool failed = false;
  const auto fail = [&](std::string_view message) {
    detail::diagnostic(errors, "error", message);
    failed = true;
  };
  const auto execute = [&](std::string_view sql) {
    if (!empty_sql(sql)) {
      try {
        print_result(output, errors, engine->query(sql, bindings), format);
      } catch (const QueryError &error) {
        fail(error.what());
      }
    }
  };
  if (interactive) {
    output << "Sourcequery. Enter .help for commands.\n";
  }
  std::string pending;
  std::string line;
  for (;;) {
    if (empty_sql(pending)) {
      pending.clear();
    }
    if (interactive) {
      output << (pending.empty() ? "sourcequery> " : "   ...> ") << std::flush;
    }
    if (!std::getline(input, line)) {
      execute(pending);
      if (input.bad()) {
        fail("could not read shell input");
      }
      if (interactive) {
        output << '\n';
      }
      break;
    }
    if (!detail::valid_utf8(line) || line.find('\0') != std::string::npos) {
      fail("shell input must be valid UTF-8 without NUL bytes");
      pending.clear();
      continue;
    }
    const auto trimmed = trim(line);
    if (pending.empty() && !trimmed.empty() && trimmed.front() == '.') {
      if (trimmed == ".reload") {
        try {
          auto replacement = std::make_unique<QueryEngine>(discover(root, errors));
          engine.swap(replacement);
        } catch (const std::exception &error) {
          fail("could not reload index: " + std::string(error.what()));
          continue;
        }
        output << "Index reloaded.\n";
        continue;
      }
      try {
        if (handle_command(bindings, format, trimmed, output)) {
          break;
        }
      } catch (const std::invalid_argument &error) {
        fail(error.what());
      }
      continue;
    }
    const auto appended_at = pending.size();
    pending += line;
    pending += '\n';
    std::size_t start = 0;
    for (auto end = pending.find(';', appended_at); end != std::string::npos;
         end = pending.find(';', end + 1)) {
      const auto statement = pending.substr(start, end + 1 - start);
      if (sqlite3_complete(statement.c_str()) != 0) {
        execute(statement);
        start = end + 1;
      }
    }
    pending.erase(0, start);
  }
  return failed && !interactive ? 1 : 0;
}
} // namespace

namespace detail {
bool valid_utf8(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    const auto rune = utf8_at(text, i);
    if (rune.size == 0) {
      return false;
    }
    i += rune.size;
  }
  return true;
}

std::string display_text(std::string_view text, std::size_t limit) {
  std::string result;
  std::size_t width = 0;
  for (std::size_t i = 0; i < text.size();) {
    const auto rune = utf8_at(text, i);
    const auto size = std::max<std::size_t>(1, rune.size);
    const auto part =
        rune.size == 0 || is_terminal_control(rune.code)
            ? escaped_code(rune.size == 0 ? static_cast<unsigned char>(text[i]) : rune.code)
            : std::string(text.substr(i, size));
    const auto part_width = display_width(part);
    const auto remaining = limit - width;
    if (remaining == 0 || part_width > remaining ||
        (i + size < text.size() && part_width == remaining)) {
      result += "…";
      break;
    }
    result += part;
    width += part_width;
    i += size;
  }
  return result;
}

void diagnostic(std::ostream &errors, std::string_view level, std::string_view message) {
  errors << level << ": " << display_text(message, 300) << '\n';
}
} // namespace detail

int run(int argc, char **argv, std::istream &input, std::ostream &output, std::ostream &errors,
        bool interactive) {
  Options options;
  try {
    options = parse_options(argc, argv);
  } catch (const std::invalid_argument &error) {
    detail::diagnostic(errors, "error", error.what());
    return 2;
  }
  if (options.help) {
    output << usage;
    return 0;
  }
  if (options.version) {
    output << "sourcequery 0.1\n";
    return 0;
  }
  try {
    const bool standalone = options.queries.size() == 1 && !options.queries.front().pack_file &&
                            !options.strict && !options.status_json;
    const auto queries = standalone ? std::vector<PackQuery>{}
                                    : expand_queries(options.queries, options.check_expectations);
    if (standalone) {
      const auto query = options.queries.front().value;
      if (!detail::valid_utf8(query)) {
        throw QueryError("query must be valid UTF-8");
      }
      if (const auto answer = QueryEngine::reference(query, options.bindings)) {
        print_result(output, errors, *answer, options.format);
        return 0;
      }
    }
    const auto root = std::filesystem::canonical(options.path);
    if (!queries.empty()) {
      return query_pack(root, options, queries, output, errors);
    }
    auto engine = std::make_unique<QueryEngine>(discover(root, errors));
    if (standalone) {
      print_result(output, errors, engine->query(options.queries.front().value, options.bindings),
                   options.format);
      return 0;
    }
    return shell(std::move(engine), root, options.bindings, options.format, input, output, errors,
                 interactive);
  } catch (const std::exception &error) {
    detail::diagnostic(errors, "error", error.what());
    return 1;
  }
}

int run(int argc, char **argv) {
#ifdef _WIN32
  const bool interactive = _isatty(_fileno(stdin)) != 0;
#else
  const bool interactive = isatty(STDIN_FILENO) != 0;
#endif
  return run(argc, argv, std::cin, std::cout, std::cerr, interactive);
}
} // namespace sq
