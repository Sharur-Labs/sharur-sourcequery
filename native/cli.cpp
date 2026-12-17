#include "cli.hpp"
#include "completion.hpp"
#include "graph_query.hpp"
#include "line_editor.hpp"
#include "pack.hpp"
#include "query_lexer.hpp"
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
#include <variant>

namespace sq {
namespace {
using query_syntax::binding_name;
using query_syntax::digit;

constexpr auto usage =
    R"(Usage: sq [PATH] [-q SQL|:NAME ...] [--pack FILE] [--jobs N] [--strict] [--status-json]
          [--param NAME=VALUE ...] [--format tree|classic]

Query a local source directory. PATH defaults to the current directory.
  -q, --query SQL|:NAME  Add one statement, directly or from a text parameter (repeatable)
  --pack FILE           Add statements from a query script
  --jobs N              Run up to N queries in parallel (1–8, default: 1)
  --strict              Fail a batch on incomplete indexing or truncated results
  --status-json         Write coverage and ordered query statuses as JSON lines
  -p, --param NAME=VALUE
                        Bind a named value (repeatable)
  --format tree|classic
                        Set TRACE output (default: tree)
  -h, --help            Show this help
  --version             Show the program version

Try -q "OVERVIEW" to list files and function signatures, or use .help in the shell.
Read a page of the code graph with -q "GRAPH CALLS LIMIT 100 JSON".
With --status-json, standard output contains batch coverage and query statuses.
Look up an API offline with -q "DANGEROUS 'strcpy'".
Find uses of an exact formal parameter with -q "LOCATE ':name'".
)";
constexpr auto shell_help = R"(End each statement with a semicolon. Use Tab for suggestions and Up for history.

DEFINITIONS value [FILE value] [LIMIT n]
CALLS TO value [FILE value] [LIMIT n]
CALLS FROM value [FILE value] [LIMIT n]
Find exact function names or call expressions. CALL TO and CALL FROM are aliases.

ARITHMETIC [FILE value] [LIMIT n]
List Rust binary +, -, * operators and checked_, saturating_ or wrapping_ method calls.

OVERVIEW [LANGUAGE value] [FILE value] [LIMIT n [OFFSET n]]
OVERVIEW SUMMARY
List files, function names and parameter names, or show totals by language.
FILE selects an exact index-relative path. LIMIT and OFFSET paginate the rows.

GRAPH [FILES | FUNCTIONS [FILE value] | CALLS [(FROM|TO|AROUND) function_id [HOPS n]]]
      [LIMIT n [OFFSET n]] [JSON]
GRAPH lists files by default. Use function IDs to follow calls from or to a function.
AROUND follows calls in both directions and shows calls between the functions it reaches.
HOPS defaults to 1. LIMIT defaults to 100 and accepts up to 1000 rows.
JSON writes one object per statement. Use its next_offset to read the next page.
IDs are scoped to the current index. A call without a unique target has a null target_id.

TRACE PARAMETER value [IN value] [FILE value] [TO value]
Use single-quoted strings or :NAME bindings for values.
FILE selects the exact index-relative origin path.
Follows resolved call hops until each branch ends or reaches a cycle.
With examples/greetings open, run
  TRACE PARAMETER 'name' IN 'greet' TO 'display';
With examples/forwarding open, run
  TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js';

LIFECYCLE FROM path LINE n COLUMN n [SYMBOL value]
          [TO path LINE n COLUMN n [SYMBOL value]] [DEPTH n]
Use one-based UTF-8 byte positions. Omit TO to inspect all observed branches.
DEPTH accepts 1–64 steps and defaults to 32.

Additional commands
LOCATE value
Find exact parameter uses by source position, including local aliases and call arguments.
Use LOCATE ':name'; LOCATE 'name'; or a named text binding such as LOCATE :parameter;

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
    while (i < text.size() && digit(text[i])) {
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
  if (equals == std::string_view::npos || !binding_name(name)) {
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
  std::string value;
  bool pack_file;
};

void resolve_inline_query(QueryInput &query, const Bindings &bindings) {
  const std::string_view value = query.value;
  if (query.pack_file || value.empty() || value.front() != ':' ||
      !binding_name(value.substr(1))) {
    return;
  }
  const std::string name(value.substr(1));
  const auto binding = bindings.find(name);
  if (binding == bindings.end()) {
    throw std::invalid_argument("missing --param " + name + "=VALUE for -q " + query.value);
  }
  const auto *statement = std::get_if<std::string>(&binding->second);
  if (statement == nullptr) {
    throw std::invalid_argument("query parameter " + query.value + " must be text");
  }
  query.value = *statement;
}

struct Options {
  std::filesystem::path path{"."};
  std::vector<QueryInput> queries;
  Bindings bindings;
  TraceFormat format = TraceFormat::tree;
  std::optional<std::size_t> jobs;
  bool strict = false;
  bool status_json = false;
  bool help = false;
  bool version = false;
};

Options parse_options(int argc, char **argv) {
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
      if (argument == "--strict" || argument == "--status-json") {
        if (argument == "--strict") {
          options.strict = true;
        } else {
          options.status_json = true;
        }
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
        options.queries.push_back({std::string(value), pack});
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
  for (auto &query : options.queries) {
    resolve_inline_query(query, options.bindings);
  }
  return options;
}

std::vector<PackQuery> expand_queries(const std::vector<QueryInput> &inputs) {
  std::vector<PackQuery> queries;
  for (const auto &input : inputs) {
    if (input.pack_file) {
      auto statements = read_query_pack(std::filesystem::path(input.value));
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
      queries.push_back({input.value, {}, 0, {}});
    }
  }
  return queries;
}

class DisplayCell {
public:
  DisplayCell(std::string_view text, std::size_t width) : text_(text), width_(width) {}
  DisplayCell(std::string &&text, std::size_t width) : text_(std::move(text)), width_(width) {}

  [[nodiscard]] std::string_view view() const {
    if (const auto *borrowed = std::get_if<std::string_view>(&text_)) {
      return *borrowed;
    }
    return std::get<std::string>(text_);
  }

  [[nodiscard]] std::size_t width() const { return width_; }

  [[nodiscard]] std::string into_string() && {
    if (auto *owned = std::get_if<std::string>(&text_)) {
      return std::move(*owned);
    }
    return std::string(view());
  }

private:
  std::variant<std::string_view, std::string> text_;
  std::size_t width_;
};

DisplayCell render_text(std::string_view text, std::size_t limit) {
  if (text.empty()) {
    return {text, 0};
  }

  // Plain ASCII can be streamed directly from the result. Bound the scan for
  // truncated cells, since their remaining bytes cannot affect the rendering.
  const auto prefix = text.substr(0, limit);
  const auto *const first_special =
      std::find_if_not(prefix.begin(), prefix.end(), [](unsigned char ch) {
        return ch >= 0x20 && ch < 0x7f;
      });
  auto width = static_cast<std::size_t>(first_special - prefix.begin());
  if (width == text.size()) {
    return {text, width};
  }
  if (width == limit) {
    const auto kept = width == 0 ? 0 : width - 1;
    return {std::string(text.substr(0, kept)) + "…", kept + 1};
  }

  std::string escaped;
  std::size_t copied = 0;
  for (auto index = width; index < text.size();) {
    const auto rune = utf8_at(text, index);
    const auto size = std::max<std::size_t>(1, rune.size);
    const bool needs_escape = rune.size == 0 || is_terminal_control(rune.code);
    const auto code = rune.size == 0 ? static_cast<unsigned char>(text[index]) : rune.code;
    const auto part = needs_escape ? escaped_code(code) : std::string{};
    const auto part_width = needs_escape ? part.size() : 1;
    const auto remaining = limit - width;
    if (part_width > remaining || (index + size < text.size() && part_width == remaining)) {
      escaped.append(text.substr(copied, index - copied));
      escaped += "…";
      return {std::move(escaped), width + 1};
    }
    if (needs_escape) {
      escaped.append(text.substr(copied, index - copied));
      escaped += part;
      copied = index + size;
    }
    width += part_width;
    index += size;
  }

  if (copied == 0) {
    return {text, width};
  }
  escaped.append(text.substr(copied));
  return {std::move(escaped), width};
}

DisplayCell render_cell(const Value &value, std::size_t text_limit) {
  if (const auto *text = std::get_if<std::string>(&value)) {
    return render_text(*text, text_limit);
  }
  if (const auto *integer = std::get_if<std::int64_t>(&value)) {
    auto text = std::to_string(*integer);
    const auto width = text.size();
    return {std::move(text), width};
  }
  if (const auto *number = std::get_if<double>(&value)) {
    std::array<char, 64> buffer{};
    const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), *number);
    return {std::string(buffer.data(), result.ptr),
            static_cast<std::size_t>(result.ptr - buffer.data())};
  }
  if (const auto *blob = std::get_if<Blob>(&value)) {
    constexpr std::string_view digits = "0123456789abcdef";
    constexpr std::size_t byte_limit = 58;
    const auto bytes = std::min(blob->size(), byte_limit);
    const bool truncated = blob->size() > byte_limit;
    const auto width = 3 + bytes * 2 + static_cast<std::size_t>(truncated);
    std::string text = "X'";
    text.reserve(width + (truncated ? 2 : 0)); // The ellipsis occupies three bytes.
    for (std::size_t i = 0; i < bytes; ++i) {
      const auto byte = (*blob)[i];
      text += digits[byte >> 4];
      text += digits[byte & 0xf];
    }
    text += truncated ? "…'" : "'";
    return {std::move(text), width};
  }
  return {std::string_view("NULL"), 4};
}

std::string display_cell(const Value &value) {
  return render_cell(value, detail::display_text_limit).into_string();
}

void print_table(std::ostream &output, const Result &result) {
  if (result.columns.empty()) {
    return;
  }
  const auto columns = result.columns.size();
  std::vector<std::size_t> widths(columns);
  std::vector<DisplayCell> cells;
  cells.reserve(columns * (result.rows.size() + 1));
  const auto add = [&](DisplayCell cell, std::size_t col) {
    const auto width = std::min(cell.width(), detail::display_text_limit);
    widths[col] = std::max(widths[col], width);
    cells.push_back(std::move(cell));
  };

  for (std::size_t col = 0; col < columns; ++col) {
    add(render_text(result.columns[col], detail::display_text_limit), col);
  }
  const auto text_limit = result.full_text ? std::numeric_limits<std::size_t>::max()
                                           : detail::display_text_limit;
  for (const auto &row : result.rows) {
    for (std::size_t col = 0; col < row.size(); ++col) {
      add(render_cell(row[col], text_limit), col);
    }
  }

  std::string line;
  std::size_t next = 0;
  const auto write_row = [&](std::size_t size) {
    line.clear();
    for (std::size_t col = 0; col < size; ++col) {
      const auto &cell = cells[next++];
      line.append(cell.view());
      if (col + 1 != size) {
        // A long value can extend past the column without widening other rows.
        line.append(widths[col] - std::min(cell.width(), widths[col]) + 2, ' ');
      }
    }
    line += '\n';
    output << line;
  };

  write_row(columns);
  line.clear();
  for (std::size_t col = 0; col < columns; ++col) {
    if (col != 0) {
      line += "  ";
    }
    line.append(widths[col], '-');
  }
  line += '\n';
  output << line;
  for (const auto &row : result.rows) {
    write_row(row.size());
  }
}

void print_breadcrumbs(std::ostream &output, std::string_view breadcrumbs) {
  const auto rendered = render_text(breadcrumbs, std::numeric_limits<std::size_t>::max());
  const auto text = rendered.view();
  output << "  Breadcrumbs  ";
  if (rendered.width() <= 85) {
    output << text << '\n';
    return;
  }
  std::size_t start = 0;
  for (auto end = text.find(" -> "); end != std::string_view::npos; end = text.find(" -> ", start)) {
    output << text.substr(start, end - start) << "\n               -> ";
    start = end + 4;
  }
  output << text.substr(start) << '\n';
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

void print_graph_json(std::ostream &output, const Result &result) {
  output << R"({"rows":[)";
  bool first = true;
  for (const auto &row : result.rows) {
    if (!first) {
      output << ',';
    }
    first = false;
    output << '{';
    for (std::size_t i = 0; i < result.columns.size(); ++i) {
      if (i != 0) {
        output << ',';
      }
      const auto &column = result.columns[i];
      const auto &value = row[i];
      output << json_string(column) << ':';
      if (const auto *integer = std::get_if<std::int64_t>(&value)) {
        if (column == "has_errors") {
          output << (*integer != 0 ? "true" : "false");
        } else {
          output << *integer;
        }
      } else if (const auto *string = std::get_if<std::string>(&value)) {
        output << json_string(*string);
      } else {
        output << "null";
      }
    }
    output << '}';
  }
  output << R"(],"next_offset":)";
  if (result.truncated) {
    output << result.graph_offset + result.rows.size();
  } else {
    output << "null";
  }
  output << "}\n" << std::flush;
}

void print_result(std::ostream &output, std::ostream &errors, const Result &result,
                  TraceFormat format, const std::vector<Rule> &rules,
                  QueryEngine *engine = nullptr, std::string_view label = {}) {
  if (result.graph_json) {
    print_graph_json(output, result);
    return;
  }
  if (result.trace && format == TraceFormat::tree) {
    print_tree(output, result, rules, engine);
  } else {
    if (result.trace) {
      print_hops(output, result);
    } else {
      print_table(output, result);
    }
    visit_rule_labels(result, rules, [&](const RuleLabel &annotation) {
      output << detail::display_text(annotation.path) << ':' << annotation.line << ':'
             << annotation.column << ' ';
      print_rule_label(output, annotation);
      output << '\n';
    });
  }
  print_truncation(errors, result, label);
}

void print_status_json(std::ostream &output, std::size_t index, const PackQuery &query,
                       const PackOutcome &outcome, const std::vector<Rule> &rules) {
  output << R"({"type":"query","id":)" << json_string(pack_query_id(query, index)) << R"(,"index":)"
         << index + 1 << R"(,"status":)" << json_string(pack_status_name(pack_status(outcome)));
  if (query.source.empty()) {
    output << R"(,"source":null,"line":null)";
  } else {
    output << R"(,"source":)" << json_string(query.source) << R"(,"line":)" << query.line;
  }
  if (const auto *result = std::get_if<Result>(&outcome)) {
    output << R"(,"rows":)" << result->rows.size();
    bool first = true;
    visit_rule_labels(*result, rules, [&](const RuleLabel &label) {
      output << (first ? R"(,"labels":[)" : ",");
      first = false;
      output << R"({"row":)" << label.row + 1 << R"(,"path":)" << json_string(label.path)
             << R"(,"line":)" << label.line << R"(,"column":)" << label.column
             << R"(,"rule":)" << json_string(label.name) << R"(,"message":)"
             << json_string(label.message) << '}';
    });
    if (!first) {
      output << ']';
    }
  } else {
    output << R"(,"rows":null,"error":)" << json_string(std::get<std::string>(outcome));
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

bool graph_json_requested(std::string_view sql) {
  using namespace query_syntax;
  Lexer lexer(sql);
  auto last = lexer.next();
  if (!keyword(last, "GRAPH")) {
    return false;
  }
  for (auto token = lexer.next(); token.kind != Kind::end; token = lexer.next()) {
    if (token.text == ";") {
      break;
    }
    last = token;
  }
  return keyword(last, "JSON");
}

void print_pack_outcome(std::ostream &output, std::ostream &errors, const Options &options,
                        std::size_t index, const PackQuery &query, const PackOutcome &outcome,
                        const std::vector<Rule> &rules, QueryEngine &engine) {
  const auto label = query_label(index, query);
  const auto *result = std::get_if<Result>(&outcome);
  if (options.status_json) {
    print_status_json(output, index, query, outcome, rules);
    if (result != nullptr) {
      print_truncation(errors, *result, label);
    }
  } else if (result != nullptr && result->graph_json) {
    print_graph_json(output, *result);
  } else if (result != nullptr || !graph_json_requested(query.sql)) {
    if (index != 0) {
      output << '\n';
    }
    output << "== " << label << " ==\n";
    if (result != nullptr) {
      print_result(output, errors, *result, options.format, rules, &engine, label);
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
}

int print_query_pack(QueryEngine &engine, const Options &options,
                     const std::vector<PackQuery> &queries, const PackCoverage &coverage,
                     const std::vector<Rule> &rules, std::ostream &output,
                     std::ostream &errors) {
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
                   print_pack_outcome(output, errors, options, index, query, outcome, rules,
                                      engine);
                   const auto status = pack_status(outcome);
                   failed = failed || status == PackStatus::error ||
                            (options.strict && status == PackStatus::truncated);
                 });
  return failed ? 1 : 0;
}

int query_pack(const std::filesystem::path &root, const Options &options,
               const std::vector<PackQuery> &queries, std::ostream &output, std::ostream &errors) {
  std::unique_ptr<QueryEngine> engine;
  PackCoverage coverage;
  std::vector<Rule> rules;
  {
    std::ostringstream discovery;
    auto files = discover(root, discovery, &rules);
    const auto warnings = discovery.str();
    errors << warnings;
    coverage = pack_coverage(
        files, static_cast<std::size_t>(std::count(warnings.begin(), warnings.end(), '\n')));
    engine = std::make_unique<QueryEngine>(std::move(files));
  }
  return print_query_pack(*engine, options, queries, coverage, rules, output, errors);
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
  } else if (command == ".unset" && binding_name(arguments)) {
    bindings.erase(std::string(arguments));
  } else {
    throw std::invalid_argument("unknown or malformed shell command. Enter .help for commands.");
  }
  return false;
}

// Repeating a navigation command against the same immutable index can reuse
// its rendered answer, including rule labels. Keep only small, complete
// responses. Larger results stream out in chunks without retaining a copy.
class ShellReplies : private std::streambuf {
public:
  explicit ShellReplies(std::ostream &output) : output_(output) {}

  void clear() {
    for (auto &entry : entries_) {
      entry.first.clear();
      entry.second.clear();
    }
  }

  bool replay(std::string_view sql) {
    for (const auto &[key, text] : entries_) {
      if (sql == key) {
        output_ << text;
        return true;
      }
    }
    return false;
  }

  void render(std::string_view sql, const Result &result, std::ostream &errors,
              TraceFormat format, const std::vector<Rule> &rules, QueryEngine &engine) {
    if (result.truncated || sql.size() > 2048 ||
        (result.builtin == Builtin::none &&
         !query_syntax::keyword(query_syntax::Lexer(sql).next(), "OVERVIEW"))) {
      print_result(output_, errors, result, format, rules, &engine);
      return;
    }
    streamed_ = false;
    reset_buffer();
    std::ostream buffer(this);
    print_result(buffer, errors, result, format, rules, &engine);
    const std::string_view text(pbase(), static_cast<std::size_t>(pptr() - pbase()));
    output_ << text;
    if (!streamed_ && buffer && output_) {
      entries_[next_] = {std::string(sql), std::string(text)};
      next_ = (next_ + 1) % entries_.size();
    }
  }

private:
  void reset_buffer() { setp(storage_.data(), storage_.data() + storage_.size()); }

  int_type overflow(int_type value) override {
    streamed_ = true;
    output_.write(pbase(), pptr() - pbase());
    reset_buffer();
    return traits_type::eq_int_type(value, traits_type::eof()) ? traits_type::not_eof(value)
                                                              : sputc(traits_type::to_char_type(value));
  }

  std::ostream &output_;
  std::array<char, 32 * 1024> storage_;
  std::array<std::pair<std::string, std::string>, 4> entries_;
  std::size_t next_ = 0;
  bool streamed_ = false;
};

int shell(std::unique_ptr<QueryEngine> engine, const std::filesystem::path &root,
          Bindings &bindings, TraceFormat format, std::vector<Rule> rules, std::istream &input,
          std::ostream &output, std::ostream &errors, bool interactive, LineEditor *editor) {
  bool failed = false;
  const auto fail = [&](std::string_view message) {
    detail::diagnostic(errors, "error", message);
    failed = true;
  };
  ShellReplies replies(output);
  const auto execute = [&](std::string_view sql) {
    if (!empty_sql(sql) && !replies.replay(sql)) {
      try {
        replies.render(sql, engine->query(sql, bindings), errors, format, rules, *engine);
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
  const LineCompleter complete = [&](std::string_view current, std::size_t cursor) {
    LineCompletion line_result;
    // The parser can see prior lines, but libedit can only replace the editable line.
    if (cursor > current.size() || pending.size() + current.size() > 100'000) {
      return line_result;
    }
    auto choices = sq::complete(pending + std::string(current), pending.size() + cursor,
                                engine.get(), bindings);
    if (choices.replace_begin < pending.size() || choices.replace_end < pending.size()) {
      return line_result;
    }
    line_result.replace_begin = choices.replace_begin - pending.size();
    line_result.replace_end = choices.replace_end - pending.size();
    line_result.incomplete = choices.incomplete;
    for (auto &item : choices.suggestions) {
      line_result.suggestions.push_back({std::move(item.replacement), std::move(item.display)});
    }
    return line_result;
  };
  for (;;) {
    if (empty_sql(pending)) {
      pending.clear();
    }
    const char *prompt = pending.empty() ? "sourcequery> " : "   ...> ";
    const auto read_line = [&] {
      if (editor) {
        output.flush();
        return editor->read(prompt, line, complete);
      }
      if (interactive) {
        output << prompt << std::flush;
      }
      if (std::getline(input, line)) {
        return LineEditor::Status::line;
      }
      return input.bad() ? LineEditor::Status::error : LineEditor::Status::eof;
    };
    const auto status = read_line();
    if (status != LineEditor::Status::line) {
      execute(pending);
      if (status == LineEditor::Status::error) {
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
    if (editor && !trimmed.empty()) {
      editor->remember(line);
    }
    if (pending.empty() && !trimmed.empty() && trimmed.front() == '.') {
      // Commands can change the format, named bindings, rules or index.
      replies.clear();
      if (trimmed == ".reload") {
        try {
          std::vector<Rule> replacement_rules;
          auto replacement =
              std::make_unique<QueryEngine>(discover(root, errors, &replacement_rules));
          engine.swap(replacement);
          rules.swap(replacement_rules);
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

bool safe_terminal_text(std::string_view text) {
  for (std::size_t i = 0; i < text.size();) {
    const auto rune = utf8_at(text, i);
    if (rune.size == 0 || is_terminal_control(rune.code)) {
      return false;
    }
    i += rune.size;
  }
  return true;
}

std::string display_text(std::string_view text, std::size_t limit) {
  return render_text(text, limit).into_string();
}

void diagnostic(std::ostream &errors, std::string_view level, std::string_view message) {
  errors << level << ": " << display_text(message, 300) << '\n';
}
} // namespace detail

int run(int argc, char **argv, std::istream &input, std::ostream &output, std::ostream &errors,
        bool interactive, LineEditor *editor) {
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
    output << "sourcequery 0.4\n";
    return 0;
  }
  try {
    const bool standalone = options.queries.size() == 1 && !options.queries.front().pack_file &&
                            !options.strict && !options.status_json;
    const auto queries = standalone ? std::vector<PackQuery>{} : expand_queries(options.queries);
    if (standalone) {
      const auto &query = options.queries.front().value;
      if (!detail::valid_utf8(query) || query.find('\0') != std::string::npos) {
        throw QueryError("query must be valid UTF-8 without NUL bytes");
      }
      if (const auto answer = QueryEngine::reference(query, options.bindings)) {
        print_result(output, errors, *answer, options.format, {});
        return 0;
      }
    }
    const auto root = std::filesystem::canonical(options.path);
    if (!queries.empty()) {
      return query_pack(root, options, queries, output, errors);
    }
    std::vector<Rule> rules;
    auto files = discover(root, errors, &rules);
    if (standalone) {
      const auto &query = options.queries.front().value;
      if (query_syntax::keyword(query_syntax::Lexer(query).next(), "GRAPH")) {
        print_result(output, errors, query_snapshot_graph(files, query, options.bindings),
                     options.format, rules);
        return 0;
      }
    }
    auto engine = std::make_unique<QueryEngine>(std::move(files));
    if (standalone) {
      print_result(output, errors, engine->query(options.queries.front().value, options.bindings),
                   options.format, rules, engine.get());
      return 0;
    }
    return shell(std::move(engine), root, options.bindings, options.format, std::move(rules), input,
                 output, errors, interactive, editor);
  } catch (const std::exception &error) {
    detail::diagnostic(errors, "error", error.what());
    return 1;
  }
}

} // namespace sq
