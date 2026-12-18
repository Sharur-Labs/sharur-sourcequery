#include "graph_query.hpp"
#include "flow.hpp"
#include "graph.hpp"
#include "query_lexer.hpp"

#include <charconv>
#include <limits>
#include <numeric>
#include <unordered_map>
#include <utility>

namespace sq {
namespace {
using query_syntax::keyword;
using query_syntax::Kind;
using query_syntax::Lexer;
using query_syntax::Token;

enum class View { files, functions, calls };
enum class Direction { outgoing, incoming, around };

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
    std::optional<Direction> direction;
    if (accept("FROM")) {
      direction = Direction::outgoing;
    } else if (accept("TO")) {
      direction = Direction::incoming;
    } else if (accept("AROUND")) {
      direction = Direction::around;
    }
    if (direction) {
      const auto id = integer("function_id", 1, std::numeric_limits<std::uint32_t>::max());
      request.walk = Walk{*direction, static_cast<std::uint32_t>(id)};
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
                     "CALLS [(FROM|TO|AROUND) function_id [HOPS n]]] [LIMIT n [OFFSET n]] [JSON].");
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

void calls_around(const CodeGraph &graph, const Walk &walk, Page &page) {
  const auto distances = graph_distances(graph, walk.function, walk.hops);
  // Retain the directed call sites and original order from the snapshot.
  for (const auto &call : graph.calls) {
    const auto from = distances[call.from - 1];
    const auto to = call.to == 0 ? from : distances[call.to - 1];
    if (from == graph_unreachable || to == graph_unreachable) {
      continue;
    }
    const auto hop = std::max({std::size_t{1}, from, to});
    if (!page.add([&] { return call_row(graph, call, hop); })) {
      return;
    }
  }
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
  if (request.walk && request.walk->direction == Direction::around) {
    calls_around(graph, *request.walk, page);
    return;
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

std::vector<std::size_t> graph_distances(const CodeGraph &graph, std::uint32_t focus,
                                         std::size_t hops) {
  std::vector<std::size_t> distances(graph.functions.size(), graph_unreachable);
  const auto valid = [&](std::uint32_t id) { return id != 0 && id <= distances.size(); };
  if (!valid(focus)) {
    return distances;
  }
  distances[focus - 1] = 0;
  if (hops == 0) {
    return distances;
  }

  // Record both directions in a compact adjacency list. Unresolved calls
  // cannot extend the walk. Parallel sites share the same endpoint distance.
  std::vector<std::size_t> offsets(distances.size() + 1);
  for (const auto &call : graph.calls) {
    if (valid(call.from) && valid(call.to)) {
      ++offsets[call.from];
      ++offsets[call.to];
    }
  }
  std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
  std::vector<std::uint32_t> neighbors(offsets.back());
  {
    auto cursor = offsets;
    for (const auto &call : graph.calls) {
      if (valid(call.from) && valid(call.to)) {
        neighbors[cursor[call.from - 1]++] = call.to;
        neighbors[cursor[call.to - 1]++] = call.from;
      }
    }
  }

  std::vector<std::uint32_t> queue{focus};
  for (std::size_t head = 0; head < queue.size(); ++head) {
    const auto from = queue[head];
    if (distances[from - 1] == hops) {
      break; // The remaining queued functions are at the same distance.
    }
    for (auto index = offsets[from - 1]; index < offsets[from]; ++index) {
      const auto to = neighbors[index];
      if (distances[to - 1] == graph_unreachable) {
        distances[to - 1] = distances[from - 1] + 1;
        queue.push_back(to);
      }
    }
  }
  return distances;
}

namespace {
Result graph_page(const CodeGraph &graph, const GraphQuery &request) {
  Page page(request);
  switch (request.view) {
  case View::files:
    files(graph, page);
    break;
  case View::functions:
    functions(graph, request, page);
    break;
  case View::calls:
    calls(graph, request, page);
    break;
  }
  return std::move(page.result);
}
} // namespace

Result query_graph(const QueryEngine &engine, std::string_view sql, const Bindings &parameters) {
  const auto request = parse(sql, parameters);
  return graph_page(*engine.code_graph(), request);
}

Result query_snapshot_graph(const std::vector<SourceFile> &snapshot, std::string_view sql,
                            const Bindings &parameters) {
  const auto request = parse(sql, parameters);
  CodeGraph graph;
  std::unordered_map<const Function *, std::uint32_t> ids;
  constexpr auto max_id = std::numeric_limits<std::uint32_t>::max();
  if (snapshot.size() > max_id) {
    throw QueryError("Code graph capacity exceeded.");
  }
  std::size_t function_count = 0, call_count = 0;
  for (const auto &source : snapshot) {
    if (source.functions.size() > max_id - function_count) {
      throw QueryError("Code graph capacity exceeded.");
    }
    function_count += source.functions.size();
    if (request.view == View::calls) {
      for (const auto &fn : source.functions) {
        call_count += fn.calls.size();
      }
    }
  }
  if (request.view != View::files) {
    graph.functions.reserve(function_count);
  }
  if (request.view == View::calls) {
    ids.reserve(function_count);
    graph.calls.reserve(call_count);
  }
  graph.files.reserve(snapshot.size());
  for (const auto &source : snapshot) {
    const auto file_id = static_cast<std::uint32_t>(graph.files.size() + 1);
    auto &file = graph.files.emplace_back(GraphFile{source.path, source.language, source.has_errors});
    file.functions = source.functions.size();
    for (const auto &fn : source.functions) {
      file.calls += fn.calls.size();
      if (request.view == View::files) {
        continue;
      }
      graph.functions.push_back({file_id, fn.name, fn.line, fn.column});
      if (request.view != View::calls) {
        continue;
      }
      const auto id = static_cast<std::uint32_t>(graph.functions.size());
      ids.emplace(&fn, id);
      for (const auto &call : fn.calls) {
        graph.calls.push_back({id, 0, call.callee, {}, call.line, call.column});
      }
    }
  }
  // visit_links emits exactly one resolution per call in snapshot order,
  // including calls with no arguments. Other views only need site counts.
  if (!graph.calls.empty()) {
    std::size_t index = 0;
    visit_links(snapshot, {}, [&](const Call &, const CallResolution &target) {
      auto &call = graph.calls.at(index++);
      call.to = target.function ? ids.at(target.function) : 0;
      call.status = target.status;
    });
    if (index != graph.calls.size()) {
      throw QueryError("Incomplete graph target index.");
    }
  }
  return graph_page(graph, request);
}
} // namespace sq
