#include "trace.hpp"
#include "reference.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <limits>
#include <utility>

namespace sq {
namespace {
std::string cross_sql(const Bindings &bindings);
} // namespace

TraceQuery compile_origin_trace(std::int64_t parameter_id, int depth) {
  if (depth < 1 || depth > 16) {
    throw QueryError("TRACE DEPTH expects an integer from 1 through 16.");
  }
  Bindings bindings{{"origin_id", parameter_id}, {"depth", std::int64_t{depth}}};
  return TraceQuery{cross_sql(bindings), std::move(bindings), true};
}

namespace {
constexpr std::string_view syntax =
    "TRACE PARAMETER value [IN value] [FILE value] [TO value] [DEPTH n] [LIMIT n]";
constexpr std::string_view locate_syntax = "LOCATE value LINE n";

enum class Kind : std::uint8_t { end, word, text, binding, integer, punctuation };

struct Token {
  Kind kind;
  std::string_view text;
};

bool word_start(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

bool digit(char ch) { return ch >= '0' && ch <= '9'; }

bool word_char(char ch) { return word_start(ch) || digit(ch); }

class Lexer {
public:
  explicit Lexer(std::string_view input) : input_(input) {}

  [[nodiscard]] std::string_view remaining() const { return input_; }

  Token next() {
    skip_trivia();
    if (input_.empty()) {
      return {Kind::end, {}};
    }
    const auto first = input_.front();
    if (first == '\'') {
      return quoted();
    }
    if (digit(first)) {
      return consume_while(Kind::integer, 1, digit);
    }
    if (word_start(first)) {
      return consume_while(Kind::word, 1, word_char);
    }
    if (first == ':' && input_.size() > 1 && word_start(input_[1])) {
      return consume_while(Kind::binding, 2, word_char);
    }
    return consume(Kind::punctuation, 1);
  }

private:
  Token consume(Kind kind, std::size_t size) {
    Token token{kind, input_.substr(0, size)};
    input_.remove_prefix(size);
    return token;
  }

  Token consume_while(Kind kind, std::size_t size, bool (*accept)(char)) {
    while (size < input_.size() && accept(input_[size])) {
      ++size;
    }
    return consume(kind, size);
  }

  Token quoted() {
    auto quote = input_.find('\'', 1);
    while (quote != std::string_view::npos) {
      const auto next = quote + 1;
      if (next == input_.size() || input_[next] != '\'') {
        return consume(Kind::text, next);
      }
      quote = input_.find('\'', next + 1);
    }
    return consume(Kind::punctuation, input_.size());
  }

  void skip_trivia() {
    while (!input_.empty()) {
      if (std::isspace(static_cast<unsigned char>(input_.front())) != 0) {
        input_.remove_prefix(1);
      } else if (input_.substr(0, 2) == "--") {
        const auto end = input_.find_first_of("\r\n", 2);
        input_.remove_prefix(std::min(end, input_.size()));
      } else if (input_.substr(0, 2) == "/*") {
        const auto end = input_.find("*/", 2);
        if (end == std::string_view::npos) {
          return;
        }
        input_.remove_prefix(end + 2);
      } else {
        return;
      }
    }
  }

  std::string_view input_;
};

bool keyword(Token token, std::string_view expected) {
  return token.kind == Kind::word &&
         std::equal(token.text.begin(), token.text.end(), expected.begin(), expected.end(),
                    [](char actual, char upper) {
                      return std::toupper(static_cast<unsigned char>(actual)) == upper;
                    });
}

std::string read_text(Token token, const Bindings &parameters, std::string_view command = "TRACE") {
  if (token.kind == Kind::text) {
    const auto text = token.text.substr(1, token.text.size() - 2);
    std::string value;
    value.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
      value += text[index];
      if (text[index] == '\'') {
        ++index;
      }
    }
    return value;
  }
  if (token.kind == Kind::binding) {
    const auto position = parameters.find(std::string(token.text.substr(1)));
    if (position == parameters.end()) {
      throw QueryError("No value supplied for " + std::string(token.text) + ".");
    }
    if (const auto *text = std::get_if<std::string>(&position->second)) {
      return *text;
    }
    throw QueryError(std::string(token.text) + " must be text in a " + std::string(command) +
                     " command.");
  }
  throw QueryError(std::string(command) +
                   " expects a single-quoted string or a named value such as :name.");
}

std::int64_t read_integer(Token token, std::string_view clause, std::int64_t minimum,
                          std::int64_t maximum, std::string_view command = "TRACE") {
  if (token.kind == Kind::integer) {
    std::int64_t number = 0;
    const auto *end = token.text.data() + token.text.size();
    const auto result = std::from_chars(token.text.data(), end, number);
    if (result.ec == std::errc{} && result.ptr == end && number >= minimum && number <= maximum) {
      return number;
    }
  }
  throw QueryError(std::string(command) + " " + std::string(clause) + " expects an integer from " +
                   std::to_string(minimum) + " through " + std::to_string(maximum) + ".");
}

void add_order_and_limit(std::string &sql, const Bindings &bindings, std::string_view order) {
  const auto limit = bindings.find("limit");
  // There is no output to sort for LIMIT 0.
  if (limit == bindings.end() || std::get<std::int64_t>(limit->second) != 0) {
    sql += order;
  }
  if (limit != bindings.end()) {
    sql += " LIMIT :limit";
  }
}

std::string local_sql(const Bindings &bindings) {
  std::string sql =
      R"sql(SELECT step.path, step.function_name, step.parameter, step.via, step.callee,
       step.argument_position, step.argument, step.call_line,
       step.parameter_id, step.function_line, definition.column, site.column,
       CAST(step.argument_id AS TEXT), ''
FROM flows AS step
JOIN functions AS definition ON definition.id = step.function_id
JOIN calls AS site ON site.id = step.call_id
WHERE step.parameter = :parameter)sql";
  if (bindings.count("function_name") != 0) {
    sql += " AND step.function_name = :function_name";
  }
  if (bindings.count("path") != 0) {
    sql += " AND step.path = :path";
  }
  if (bindings.count("callee") != 0) {
    sql += " AND step.callee = :callee";
  }
  add_order_and_limit(sql, bindings,
                      " ORDER BY step.path, step.function_line, step.call_line, step.call_id, "
                      "step.argument_position, step.parameter_position, step.via");
  return sql;
}

std::string walk_sql(const Bindings &bindings) {
  constexpr std::string_view location =
      "step.path || ':' || step.call_line || ':' || step_call.column || "
      "'[argument ' || step.argument_position || ']'";
  constexpr std::string_view callee_label =
      "CASE WHEN length(step.callee) > 60 THEN substr(step.callee, 1, 59) || '…' "
      "ELSE substr(step.callee, 1, 60) END";

  std::string sql = R"sql(
WITH RECURSIVE
origin AS (
    SELECT parameter.id, file.path, definition.name AS function_name,
           definition.line, definition.column, parameter.name AS parameter_name,
           parameter.position
    FROM parameters AS parameter
    JOIN functions AS definition ON definition.id = parameter.function_id
    JOIN files AS file ON file.id = definition.file_id
    WHERE )sql";
  sql += bindings.count("origin_id") != 0 ? "parameter.id = :origin_id"
                                          : "parameter.name = :parameter";
  if (bindings.count("function_name") != 0) {
    sql += " AND definition.name = :function_name";
  }
  if (bindings.count("path") != 0) {
    sql += " AND file.path = :path";
  }
  sql += R"sql(
),
walk(origin_id, parameter_id, argument_id, hop, visited, breadcrumbs,
     argument_path, parent_chain, callee_label) AS (
    SELECT origin.id, step.parameter_id, step.argument_id, 1,
           ',' || origin.id || ',', )sql";
  sql += location;
  sql += ", CAST(step.argument_id AS TEXT), '', ";
  sql += callee_label;
  sql += R"sql(
    FROM origin
    JOIN flows AS step ON step.parameter_id = origin.id
    JOIN calls AS step_call ON step_call.id = step.call_id
    UNION ALL
    SELECT walk.origin_id, step.parameter_id, step.argument_id, walk.hop + 1,
           walk.visited || step.parameter_id || ',', walk.breadcrumbs || ' -> ' || )sql";
  sql += location;
  sql += R"sql(,
           walk.argument_path || '/' || step.argument_id,
           CASE WHEN walk.hop = 1 THEN walk.callee_label
                ELSE walk.parent_chain || ' → ' || walk.callee_label END, )sql";
  sql += callee_label;
  sql += R"sql(
    FROM walk
    CROSS JOIN argument_links AS link ON link.argument_id = walk.argument_id
    CROSS JOIN flows AS step ON step.parameter_id = link.target_parameter_id
    JOIN calls AS step_call ON step_call.id = step.call_id
    WHERE walk.hop < :depth AND link.status = 'resolved'
      AND instr(walk.visited, ',' || link.target_parameter_id || ',') = 0
))sql";
  return sql;
}

std::string cross_sql(const Bindings &bindings) {
  auto sql = walk_sql(bindings);
  sql += R"sql(
SELECT walk.hop, origin.path AS origin_path, origin.function_name AS origin_function,
       origin.line AS origin_line, origin.parameter_name AS origin_parameter,
       step.path, step.function_name, step.parameter, step.via, step.callee,
       step.argument_position, step.argument, step.call_line,
       target_file.path AS target_path, target_function.name AS target_function,
       target.name AS target_parameter, target.line AS target_line,
       CASE
           WHEN link.status != 'resolved' THEN link.status
           WHEN instr(walk.visited, ',' || link.target_parameter_id || ',') > 0 THEN 'cycle'
           WHEN NOT EXISTS (
               SELECT 1 FROM _flow_edges WHERE parameter_id = target.id
           ) THEN 'terminal'
           WHEN walk.hop = :depth THEN 'depth_limit'
           ELSE 'resolved'
       END AS status,
       walk.breadcrumbs,
       origin.id, origin.line, origin.column, step_call.column, walk.argument_path, walk.parent_chain
FROM walk
CROSS JOIN origin ON origin.id = walk.origin_id
CROSS JOIN flows AS step ON step.parameter_id = walk.parameter_id AND step.argument_id = walk.argument_id
JOIN calls AS step_call ON step_call.id = step.call_id
JOIN argument_links AS link ON link.argument_id = step.argument_id
LEFT JOIN parameters AS target ON target.id = link.target_parameter_id
LEFT JOIN functions AS target_function ON target_function.id = target.function_id
LEFT JOIN files AS target_file ON target_file.id = target_function.file_id)sql";
  // CROSS JOIN keeps the current walk row ahead of its indexed lookups. A callee filter
  // affects the output. The recursive walk still follows every earlier hop.
  if (bindings.count("callee") != 0) {
    sql += " WHERE step.callee = :callee";
  }
  add_order_and_limit(sql, bindings, R"sql(
ORDER BY origin.path, origin.line, origin.column, origin.position, origin.id, walk.hop,
         step.path, step.call_line, step_call.column, step.argument_position, walk.breadcrumbs,
         step.argument_id)sql");
  return sql;
}

constexpr std::string_view definitions_sql = R"sql(
SELECT file.path, definition.line, definition.column, definition.end_line,
       definition.name AS function_name
FROM functions AS definition
JOIN files AS file ON file.id = definition.file_id
WHERE definition.name = :name)sql";

constexpr std::string_view calls_sql = R"sql(
SELECT file.path, call.line, call.column, definition.name AS caller, call.callee
FROM calls AS call
JOIN functions AS definition ON definition.id = call.function_id
JOIN files AS file ON file.id = definition.file_id
WHERE )sql";

constexpr auto overview_sql = R"sql(
SELECT language, files, definitions, call_sites, files_with_parse_errors
FROM language_totals ORDER BY language)sql";

} // namespace

std::optional<LifecycleQuery> compile_lifecycle(std::string_view input, const Bindings &parameters) {
  Lexer lexer(input);
  if (!keyword(lexer.next(), "LIFECYCLE")) {
    return std::nullopt;
  }
  constexpr std::string_view command = "LIFECYCLE";
  auto next = lexer.next();
  const auto expect = [&](std::string_view word) {
    if (!keyword(next, word)) {
      throw QueryError("LIFECYCLE expected " + std::string(word) + ".");
    }
    next = lexer.next();
  };
  const auto text = [&]() {
    auto value = read_text(next, parameters, command);
    if (value.empty() || value.find('\0') != std::string::npos) {
      throw QueryError("LIFECYCLE requires nonempty paths and symbols without null bytes.");
    }
    next = lexer.next();
    return value;
  };
  const auto coordinate = [&](std::string_view word) {
    expect(word);
    auto value = read_integer(next, word, 1, std::numeric_limits<int>::max(), command);
    next = lexer.next();
    return static_cast<int>(value);
  };
  const auto anchor = [&]() {
    LifecycleAnchor result;
    result.path = text();
    result.line = coordinate("LINE");
    result.column = coordinate("COLUMN");
    if (keyword(next, "SYMBOL")) {
      next = lexer.next();
      result.symbol = text();
    }
    return result;
  };

  LifecycleQuery request;
  expect("FROM");
  request.source = anchor();
  if (keyword(next, "TO")) {
    next = lexer.next();
    request.destination = anchor();
  }
  if (keyword(next, "DEPTH")) {
    request.depth = static_cast<std::size_t>(read_integer(lexer.next(), "DEPTH", 1, 64, command));
    next = lexer.next();
  }
  if (next.kind == Kind::punctuation && next.text == ";") {
    next = lexer.next();
  }
  if (next.kind != Kind::end) {
    throw QueryError("Unexpected input after LIFECYCLE. Use .help to see the supported clauses.");
  }
  return request;
}

std::optional<TraceQuery> compile_navigation(std::string_view input, const Bindings &parameters) {
  Lexer lexer(input);
  const auto first = lexer.next();
  if (keyword(first, "OVERVIEW")) {
    auto token = lexer.next();
    if (token.kind == Kind::punctuation && token.text == ";") {
      token = lexer.next();
    }
    if (token.kind != Kind::end) {
      throw QueryError("Expected OVERVIEW with no clauses.");
    }
    return TraceQuery{overview_sql, {}, false};
  }

  const bool definitions = keyword(first, "DEFINITIONS");
  std::string_view command = "DEFINITIONS";
  bool calls_from = false;
  if (!definitions) {
    if (!keyword(first, "CALLS")) {
      return std::nullopt;
    }
    const auto direction = lexer.next();
    calls_from = keyword(direction, "FROM");
    if (!calls_from && !keyword(direction, "TO")) {
      throw QueryError("Expected CALLS TO or CALLS FROM.");
    }
    command = calls_from ? "CALLS FROM" : "CALLS TO";
  }

  Bindings bindings{{"name", read_text(lexer.next(), parameters, command)}};
  auto token = lexer.next();
  if (keyword(token, "FILE")) {
    auto path = read_text(lexer.next(), parameters, command);
    if (path.empty() || path.find('\0') != std::string::npos) {
      throw QueryError(std::string(command) + " requires a nonempty path without null bytes.");
    }
    bindings.emplace("path", std::move(path));
    token = lexer.next();
  }
  if (keyword(token, "LIMIT")) {
    bindings.emplace(
        "limit", read_integer(lexer.next(), "LIMIT", 0, std::numeric_limits<std::int64_t>::max(),
                              command));
    token = lexer.next();
  }
  if (token.kind == Kind::punctuation && token.text == ";") {
    token = lexer.next();
  }
  if (token.kind != Kind::end) {
    throw QueryError("Expected " + std::string(command) + " value [FILE value] [LIMIT n].");
  }

  std::string sql(definitions ? definitions_sql : calls_sql);
  if (!definitions) {
    sql += calls_from ? "definition.name = :name" : "call.callee = :name";
  }
  if (bindings.count("path") != 0) {
    sql += " AND file.path = :path";
  }
  sql += definitions ? " ORDER BY file.path, definition.line, definition.column, definition.id"
                     : " ORDER BY file.path, call.line, call.column, call.id";
  if (bindings.count("limit") != 0) {
    sql += " LIMIT :limit";
  }
  return TraceQuery{std::move(sql), std::move(bindings), false};
}

std::optional<TraceQuery> compile_trace(std::string_view input, const Bindings &parameters) {
  Lexer lexer(input);
  if (!keyword(lexer.next(), "TRACE")) {
    return std::nullopt;
  }
  if (!keyword(lexer.next(), "PARAMETER")) {
    throw QueryError("Expected " + std::string(syntax) + ".");
  }

  Bindings bindings{{"parameter", read_text(lexer.next(), parameters)}};
  auto token = lexer.next();
  constexpr std::array<std::pair<std::string_view, const char *>, 3> filters = {
      {{"IN", "function_name"}, {"FILE", "path"}, {"TO", "callee"}}};
  for (const auto &[name, column] : filters) {
    if (keyword(token, name)) {
      bindings.emplace(column, read_text(lexer.next(), parameters));
      token = lexer.next();
    }
  }

  const bool cross_trace = keyword(token, "DEPTH");
  if (cross_trace) {
    bindings.emplace("depth", read_integer(lexer.next(), "DEPTH", 1, 16));
    token = lexer.next();
  }
  if (keyword(token, "LIMIT")) {
    bindings.emplace(
        "limit", read_integer(lexer.next(), "LIMIT", 0, std::numeric_limits<std::int64_t>::max()));
    token = lexer.next();
  }
  if (token.kind == Kind::punctuation && token.text == ";") {
    token = lexer.next();
  }
  if (token.kind != Kind::end) {
    throw QueryError("Expected " + std::string(syntax) + ".");
  }

  auto sql = cross_trace ? cross_sql(bindings) : local_sql(bindings);
  return TraceQuery{std::move(sql), std::move(bindings), cross_trace};
}

namespace {
std::string rule_text(Token token, const Bindings &parameters, std::size_t maximum) {
  auto value = read_text(token, parameters, "RULE");
  if (value.empty() || value.size() > maximum || value.find('\0') != std::string::npos) {
    throw QueryError("RULE requires nonempty text without NUL bytes (maximum " +
                     std::to_string(maximum) + " bytes).");
  }
  return value;
}

std::string rule_condition(Lexer &lexer, Bindings &bindings) {
  const auto metric = lexer.next();
  const bool hop = keyword(metric, "HOP");
  if (!hop && !keyword(metric, "FANOUT")) {
    throw QueryError("RULE WHEN expects HOP or FANOUT.");
  }
  const std::string name = hop ? "hop" : "fanout";
  const auto op = lexer.next();
  if (op.text != "=" && op.text != ">" && op.text != "<") {
    throw QueryError("RULE conditions use =, >= or <=.");
  }
  if (op.text != "=" && lexer.next().text != "=") {
    throw QueryError("RULE conditions use =, >= or <=.");
  }
  auto threshold = read_integer(lexer.next(), name, 1, hop ? 16 : 1000000, "RULE");
  if (!bindings.emplace(name, threshold).second) {
    throw QueryError("Each RULE metric may appear once.");
  }
  const char *comparison = " = ";
  if (op.text != "=") {
    comparison = op.text == ">" ? " >= " : " <= ";
  }
  return "edge." + name + comparison + ":" + name;
}
} // namespace

std::optional<TraceQuery> compile_rule(std::string_view input, const Bindings &parameters) {
  Lexer lexer(input);
  if (!keyword(lexer.next(), "RULE")) {
    return std::nullopt;
  }
  Bindings values{{"rule_id", rule_text(lexer.next(), parameters, 128)}};
  if (!keyword(lexer.next(), "WHEN")) {
    throw QueryError("Expected WHEN after the RULE identifier.");
  }
  std::string condition = rule_condition(lexer, values);
  auto next = lexer.next();
  if (keyword(next, "AND")) {
    condition += " AND " + rule_condition(lexer, values);
    next = lexer.next();
  }
  if (!keyword(next, "EMIT")) {
    throw QueryError("Expected EMIT after RULE conditions.");
  }
  values.emplace("message", rule_text(lexer.next(), parameters, 1024));
  if (!keyword(lexer.next(), "ON")) {
    throw QueryError("Expected ON TRACE PARAMETER after the RULE message.");
  }
  auto trace = compile_trace(lexer.remaining(), parameters);
  if (!trace || !trace->cross_trace || trace->bindings.count("callee") != 0 ||
      trace->bindings.count("limit") != 0) {
    throw QueryError("RULE requires TRACE PARAMETER with DEPTH and without TO or LIMIT.");
  }
  values.merge(trace->bindings);
  // Count children of each distinct parent path before filtering. Converging
  // routes and different roots must not inflate each other's sibling counts.
  auto sql = walk_sql(values);
  sql += R"sql(,
edge AS (
    SELECT origin_id, argument_id, parameter_id, hop, argument_path, breadcrumbs,
           count(*) OVER (
               PARTITION BY origin_id,
               substr(argument_path, 1, length(argument_path) - length(argument_id))
           ) AS fanout
    FROM walk
)
SELECT :rule_id AS rule_id, step.path, arg.line, arg.column, arg.text AS snippet,
       :message AS message, edge.hop, edge.fanout, edge.breadcrumbs
FROM edge
JOIN flows AS step ON step.parameter_id = edge.parameter_id AND step.argument_id = edge.argument_id
JOIN arguments AS arg ON arg.id = edge.argument_id
JOIN origin ON origin.id = edge.origin_id
WHERE )sql";
  sql += condition;
  sql += R"sql(
ORDER BY origin.path, origin.line, origin.column, origin.position, origin.id,
         edge.hop, step.path, arg.line, arg.column, edge.argument_path)sql";
  return TraceQuery{std::move(sql), std::move(values), false};
}

std::optional<TraceQuery> compile_locate(std::string_view input, const Bindings &parameters) {
  Lexer lexer(input);
  if (!keyword(lexer.next(), "LOCATE")) {
    return std::nullopt;
  }

  auto path = read_text(lexer.next(), parameters, "LOCATE");
  if (path.empty() || path.find('\0') != std::string::npos) {
    throw QueryError("LOCATE requires a nonempty path without null bytes.");
  }
  Bindings bindings{{"path", std::move(path)}};
  if (!keyword(lexer.next(), "LINE")) {
    throw QueryError("Expected " + std::string(locate_syntax) + ".");
  }
  bindings.emplace("line", read_integer(lexer.next(), "LINE", 1,
                                        std::numeric_limits<std::int64_t>::max(), "LOCATE"));
  auto token = lexer.next();
  if (token.kind == Kind::punctuation && token.text == ";") {
    token = lexer.next();
  }
  if (token.kind != Kind::end) {
    throw QueryError("Expected " + std::string(locate_syntax) + ".");
  }

  return TraceQuery{R"sql(
SELECT files.path, functions.name AS function_name,
       functions.line AS start_line, functions.column AS start_column, functions.end_line,
       calls.callee, calls.line AS call_line, calls.column AS call_column,
       arguments.position AS argument_position, arguments.text AS argument
FROM files
JOIN functions ON functions.file_id = files.id
LEFT JOIN calls ON calls.function_id = functions.id AND calls.line = :line
LEFT JOIN arguments ON arguments.call_id = calls.id
WHERE files.path = :path AND :line BETWEEN functions.line AND functions.end_line
ORDER BY functions.line, functions.column, functions.end_line, functions.id,
         calls.column, calls.id, arguments.position, arguments.id
)sql",
                    std::move(bindings), false};
}

// The one-shot CLI can answer reference questions before opening an index.
// Use the same parser in the shell so bindings and quoting work identically.
std::optional<Result> QueryEngine::reference(std::string_view input, const Bindings &parameters) {
  if (input.size() > max_sql_bytes) {
    throw QueryError("Query must be at most 100,000 bytes.");
  }
  if (input.find('\0') != std::string_view::npos) {
    throw QueryError("Query contains a null byte.");
  }
  Lexer lexer(input);
  if (!keyword(lexer.next(), "DANGEROUS")) {
    return std::nullopt;
  }
  const auto name = read_text(lexer.next(), parameters, "DANGEROUS");
  auto token = lexer.next();
  if (token.kind == Kind::punctuation && token.text == ";") {
    token = lexer.next();
  }
  if (token.kind != Kind::end || name.empty() || name.size() > 256 ||
      name.find_first_not_of(" \t\n\r\f\v") == std::string::npos ||
      name.find('\0') != std::string::npos) {
    throw QueryError("DANGEROUS expects one API name of 1 to 256 bytes, e.g. DANGEROUS 'strcpy'.");
  }
  return api_reference(name);
}
} // namespace sq
