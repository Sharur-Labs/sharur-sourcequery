#include "graph_query.hpp"
#include "graph.hpp"
#include "query_lexer.hpp"

#include <charconv>
#include <limits>
#include <utility>

namespace sq {
namespace {
using query_syntax::keyword;
using query_syntax::Kind;
using query_syntax::Lexer;
using query_syntax::Token;

enum class View { files, functions, calls };
enum class Direction { outgoing, incoming };

struct Walk {
  Direction direction;
  std::uint32_t function;
  std::size_t hops = 1;
};

struct GraphQuery {
  View view = View::files;
  std::optional<std::string> path;
  std::optional<Walk> walk;
  std::size_t limit = 100, offset = 0;
  bool json = false;
};

const Value &binding(Token token, const Bindings &parameters) {
  const auto found = parameters.find(std::string(token.text.substr(1)));
  if (found == parameters.end()) {
    throw QueryError("No value supplied for " + std::string(token.text) + ".");
  }
  return found->second;
}

std::size_t read_integer(Token token, const Bindings &parameters, std::string_view clause,
                         std::int64_t minimum, std::int64_t maximum) {
  std::int64_t value = -1;
  if (token.kind == Kind::integer) {
    const auto end = token.text.data() + token.text.size();
    if (std::from_chars(token.text.data(), end, value).ec != std::errc{}) {
      value = -1;
    }
  } else if (token.kind == Kind::binding) {
    if (const auto *number = std::get_if<std::int64_t>(&binding(token, parameters))) {
      value = *number;
    }
  }
  if (value < minimum || value > maximum) {
    throw QueryError("GRAPH " + std::string(clause) + " expects an integer from " +
                     std::to_string(minimum) + " through " + std::to_string(maximum) + ".");
  }
  return static_cast<std::size_t>(value);
}

std::string read_path(Token token, const Bindings &parameters) {
  if (token.kind == Kind::text) {
    return query_syntax::unquote(token);
  }
  if (token.kind == Kind::binding) {
    if (const auto *path = std::get_if<std::string>(&binding(token, parameters))) {
      return *path;
    }
  }
  throw QueryError("GRAPH FILE expects a single-quoted path or a named text value such as :path.");
}

GraphQuery parse(std::string_view sql, const Bindings &parameters) {
  Lexer lexer(sql);
  lexer.next(); // QueryEngine dispatches only statements starting with GRAPH.
  auto token = lexer.next();
  const auto accept = [&](std::string_view word) {
    if (!keyword(token, word)) {
      return false;
    }
    token = lexer.next();
    return true;
  };
  constexpr auto max_index = static_cast<std::int64_t>(
      std::min<std::uint64_t>(std::numeric_limits<std::size_t>::max(),
                              std::numeric_limits<std::int64_t>::max()));
  const auto integer = [&](std::string_view clause, std::int64_t minimum, std::int64_t maximum) {
    const auto value = read_integer(token, parameters, clause, minimum, maximum);
    token = lexer.next();
    return value;
  };

  GraphQuery request;
  if (accept("FUNCTIONS")) {
    request.view = View::functions;
    if (accept("FILE")) {
      request.path = read_path(token, parameters);
      if (request.path->empty() || request.path->find('\0') != std::string::npos) {
        throw QueryError("GRAPH FILE requires a nonempty path without null bytes.");
      }
      token = lexer.next();
    }
  } else if (accept("CALLS")) {
    request.view = View::calls;
    const bool incoming = accept("TO");
    if (incoming || accept("FROM")) {
      const auto id = integer("function_id", 1, std::numeric_limits<std::uint32_t>::max());
      request.walk = Walk{incoming ? Direction::incoming : Direction::outgoing,
                          static_cast<std::uint32_t>(id)};
      if (accept("HOPS")) {
        request.walk->hops = integer("HOPS", 1, max_index);
      }
    }
  } else {
    accept("FILES");
  }

  if (accept("LIMIT")) {
    request.limit = integer("LIMIT", 1, 1000);
    if (accept("OFFSET")) {
      request.offset = integer("OFFSET", 0, max_index);
    }
  }
  request.json = accept("JSON");
  if (token.kind == Kind::punctuation && token.text == ";") {
    token = lexer.next();
  }
  if (token.kind != Kind::end) {
    throw QueryError("Expected GRAPH [FILES | FUNCTIONS [FILE 'path'] | "
                     "CALLS [(FROM|TO) function_id [HOPS n]]] [LIMIT n [OFFSET n]] [JSON].");
  }
  return request;
}

class Page {
public:
  explicit Page(const GraphQuery &request) : skip_(request.offset), limit_(request.limit) {
    result.full_text = true;
    result.graph_json = request.json;
    result.graph_offset = request.offset;
  }

  std::size_t start(std::size_t count) { return std::min(std::exchange(skip_, 0), count); }

  // Return false after encountering the first row beyond the requested page.
  template <typename MakeRow> bool add(MakeRow make_row) {
    if (skip_ > 0) {
      --skip_;
      return true;
    }
    if (result.rows.size() == limit_) {
      result.truncated = true;
      return false;
    }
    result.rows.push_back(make_row());
    return true;
  }

  Result result;

private:
  std::size_t skip_, limit_;
};

void files(const CodeGraph &graph, Page &page) {
  page.result.columns = {"file_id", "path", "language", "functions", "calls", "has_errors"};
  for (auto index = page.start(graph.files.size()); index < graph.files.size(); ++index) {
    const auto &file = graph.files[index];
    if (!page.add([&]() -> std::vector<Value> {
          return {static_cast<std::int64_t>(index + 1), file.path, file.language,
                  static_cast<std::int64_t>(file.functions), static_cast<std::int64_t>(file.calls),
                  static_cast<std::int64_t>(file.has_errors)};
        })) {
      break;
    }
  }
}

void functions(const CodeGraph &graph, const GraphQuery &request, Page &page) {
  page.result.columns = {"function_id", "file_id", "path", "name", "line", "column"};
  const auto first = request.path ? 0 : page.start(graph.functions.size());
  for (auto index = first; index < graph.functions.size(); ++index) {
    const auto &function = graph.functions[index];
    const auto &file = graph.files[function.file - 1];
    if (request.path && file.path != *request.path) {
      continue;
    }
    if (!page.add([&]() -> std::vector<Value> {
          return {static_cast<std::int64_t>(index + 1), static_cast<std::int64_t>(function.file),
                  file.path, function.name, static_cast<std::int64_t>(function.line),
                  static_cast<std::int64_t>(function.column)};
        })) {
      break;
    }
  }
}

std::vector<Value> call_row(const CodeGraph &graph, const GraphCall &call, std::size_t hop) {
  const auto &function = graph.functions[call.from - 1];
  const Value target = call.to == 0 ? Value{} : Value{static_cast<std::int64_t>(call.to)};
  return {static_cast<std::int64_t>(call.from), target, call.callee,
          graph.files[function.file - 1].path, static_cast<std::int64_t>(call.line),
          static_cast<std::int64_t>(call.column), call.status, static_cast<std::int64_t>(hop)};
}

void calls(const CodeGraph &graph, const GraphQuery &request, Page &page) {
  page.result.columns = {"caller_id", "target_id", "callee", "path", "line", "column",
                         "status", "hop"};
  const auto endpoint = [&](const GraphCall &call) {
    return request.walk->direction == Direction::outgoing ? call.from : call.to;
  };
  if (request.walk && request.walk->function > graph.functions.size()) {
    throw QueryError("No graph function has ID " + std::to_string(request.walk->function) + ".");
  }
  if (!request.walk || request.walk->hops == 1) {
    const auto first = request.walk ? 0 : page.start(graph.calls.size());
    for (auto index = first; index < graph.calls.size(); ++index) {
      const auto &call = graph.calls[index];
      if ((!request.walk || endpoint(call) == request.walk->function) &&
          !page.add([&] { return call_row(graph, call, 1); })) {
        return;
      }
    }
    return;
  }

  const auto &walk = *request.walk;
  std::vector<std::vector<const GraphCall *>> adjacent(graph.functions.size());
  for (const auto &call : graph.calls) {
    if (const auto id = endpoint(call); id != 0) {
      adjacent[id - 1].push_back(&call);
    }
  }

  // Each call has one endpoint in this direction. Expanding each function once
  // emits all its call sites at their shortest hop, including edges in cycles.
  struct Step {
    std::uint32_t function;
    std::size_t hop;
  };
  std::vector<Step> queue{{walk.function, 1}};
  std::vector<bool> queued(graph.functions.size());
  queued[walk.function - 1] = true;
  for (std::size_t index = 0; index < queue.size(); ++index) {
    const auto step = queue[index];
    for (const auto *call : adjacent[step.function - 1]) {
      if (!page.add([&] { return call_row(graph, *call, step.hop); })) {
        return;
      }
      const auto next = walk.direction == Direction::outgoing ? call->to : call->from;
      if (step.hop < walk.hops && next != 0 && !queued[next - 1]) {
        queued[next - 1] = true;
        queue.push_back({next, step.hop + 1});
      }
    }
  }
}
} // namespace

Result query_graph(const QueryEngine &engine, std::string_view sql, const Bindings &parameters) {
  const auto request = parse(sql, parameters);
  const auto graph = engine.code_graph();
  Page page(request);
  switch (request.view) {
  case View::files:
    files(*graph, page);
    break;
  case View::functions:
    functions(*graph, request, page);
    break;
  case View::calls:
    calls(*graph, request, page);
    break;
  }
  return std::move(page.result);
}
} // namespace sq
