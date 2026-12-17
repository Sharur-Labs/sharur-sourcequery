#include "trace.hpp"
#include "query_lexer.hpp"
#include "reference.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <utility>

namespace sq {
namespace {
constexpr std::string_view syntax =
    "TRACE PARAMETER value [IN value] [FILE value] [TO value]";
constexpr std::string_view overview_syntax =
    "OVERVIEW [LANGUAGE value] [FILE value] [LIMIT n [OFFSET n]]";
constexpr std::string_view locate_syntax = "LOCATE value or LOCATE value LINE n";

using query_syntax::keyword;
using query_syntax::Kind;
using query_syntax::Lexer;
using query_syntax::Token;
using query_syntax::unquote;

bool at_statement_end(Lexer &lexer, Token token) {
  if (token.kind == Kind::punctuation && token.text == ";") {
    token = lexer.next();
  }
  return token.kind == Kind::end;
}

std::string read_text(Token token, const Bindings &parameters, std::string_view command = "TRACE") {
  if (token.kind == Kind::text) {
    return unquote(token);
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
                          std::int64_t maximum, std::string_view command) {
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

// A scoped trace can look up the file first, then its definitions and
// parameters. Unary + leaves the exact text comparison in place and keeps
// the parameter lookup on the function_id index when the name is common.
constexpr std::string_view scoped_trace_origin = R"sql(
    FROM files AS file
    CROSS JOIN functions AS definition ON definition.file_id = file.id
    CROSS JOIN parameters AS parameter ON parameter.function_id = definition.id
    WHERE file.path = :path AND +parameter.name = :parameter)sql";

constexpr std::string_view named_trace_origin = R"sql(
    FROM functions AS definition
    CROSS JOIN parameters AS parameter ON parameter.function_id = definition.id
    CROSS JOIN files AS file ON file.id = definition.file_id
    WHERE +parameter.name = :parameter)sql";

constexpr std::string_view trace_origin = R"sql(
    FROM parameters AS parameter
    JOIN functions AS definition ON definition.id = parameter.function_id
    JOIN files AS file ON file.id = definition.file_id
    WHERE parameter.name = :parameter)sql";

constexpr std::string_view exact_trace_origin = R"sql(
    FROM parameters AS parameter
    JOIN functions AS definition ON definition.id = parameter.function_id
    JOIN files AS file ON file.id = definition.file_id
    WHERE parameter.id = :id)sql";

// A TO filter first finds a conservative set of argument sites in reverse.
// A consumed result may depend on any input. The forward walk below checks
// which actual argument reaches a return in its own invocation.
constexpr std::string_view trace_reachability = R"sql(
reachable(argument_id) AS (
    SELECT arg.id FROM calls AS site
    JOIN arguments AS arg ON arg.call_id = site.id
    WHERE site.callee = :callee
    UNION
    SELECT link.argument_id
    FROM reachable
    CROSS JOIN _flow_edges AS edge ON edge.argument_id = reachable.argument_id
    CROSS JOIN argument_links AS link ON link.target_parameter_id = edge.parameter_id
    WHERE link.status = 'resolved'
    UNION
    SELECT arg.id
    FROM reachable
    CROSS JOIN _result_uses AS use ON use.consumer = reachable.argument_id
    CROSS JOIN arguments AS arg ON arg.call_id = use.producer
),
)sql";

std::string trace_sql(const Bindings &bindings) {
  constexpr std::string_view location =
      "step.path || ':' || step.call_line || ':' || step_call.column || "
      "'[argument ' || step.argument_position || ']'";
  constexpr std::string_view callee_label =
      "CASE WHEN length(step.callee) > 60 THEN substr(step.callee, 1, 59) || '…' "
      "ELSE substr(step.callee, 1, 60) END";

  const bool filter_callee = bindings.count("callee") != 0;
  const bool scope_file = bindings.count("path") != 0;
  const bool scope_function = bindings.count("function_name") != 0;
  std::string_view origin = trace_origin;
  if (bindings.count("id") != 0) {
    origin = exact_trace_origin;
  } else if (scope_file) {
    origin = scoped_trace_origin;
  } else if (scope_function && !filter_callee) {
    // An unfiltered named trace can seek the definition before its parameters.
    origin = named_trace_origin;
  }
  std::string sql = R"sql(WITH RECURSIVE
origin AS (
    SELECT parameter.id, file.path, definition.name AS function_name,
           definition.line, definition.column, parameter.name AS parameter_name,
           parameter.position, parameter.line AS parameter_line,
           parameter.column AS parameter_column, parameter.preprocessor)sql";
  sql += origin;
  if (scope_function) {
    sql += " AND definition.name = :function_name";
  }
  sql += "\n    LIMIT -1\n),\n";
  if (filter_callee) {
    sql += trace_reachability;
  }
  // A negative argument ID is an internal return event, never an output hop.
  // Frames contain the exact argument IDs to resume. Pop the active formal
  // on return so repeated calls such as f(f(x)) are not mistaken for cycles.
  sql += R"sql(walk(origin_id, parameter_id, argument_id, hop, visited, breadcrumbs,
     argument_path, parent_chain, callee_label, frames, possible, result_use) AS (
    SELECT origin.id, step.parameter_id, step.argument_id, 1,
           ',' || origin.id || ',', )sql";
  sql += location;
  sql += ", CAST(step.argument_id AS TEXT), '', ";
  sql += callee_label;
  sql += R"sql(, '', 0, NULL
    FROM origin
    JOIN flows AS step ON step.parameter_id = origin.id
    JOIN calls AS step_call ON step_call.id = step.call_id)sql";
  if (filter_callee) {
    sql += "\n    WHERE step.argument_id IN reachable";
  }
  sql += R"sql(
    UNION ALL
    SELECT walk.origin_id, step.parameter_id, step.argument_id, walk.hop + 1,
           ',' || step.parameter_id || walk.visited, walk.breadcrumbs || ' -> ' || )sql";
  sql += location;
  sql += R"sql(,
           walk.argument_path || '/' || step.argument_id,
           CASE WHEN walk.hop = 1 THEN walk.callee_label
                ELSE walk.parent_chain || ' → ' || walk.callee_label END, )sql";
  sql += callee_label;
  sql += R"sql(,
           CASE WHEN EXISTS (SELECT 1 FROM _result_uses WHERE producer = input.call_id)
                      OR (walk.frames <> '' AND input.call_id IN _return_calls)
                THEN walk.argument_id || ',' || walk.frames ELSE '' END,
           walk.possible, NULL
    FROM walk
    CROSS JOIN argument_links AS link ON link.argument_id = walk.argument_id
    CROSS JOIN arguments AS input ON input.id = walk.argument_id
    CROSS JOIN flows AS step ON step.parameter_id = link.target_parameter_id
    JOIN calls AS step_call ON step_call.id = step.call_id
    WHERE link.status = 'resolved'
      AND instr(walk.visited, ',' || link.target_parameter_id || ',') = 0)sql";
  if (filter_callee) {
    sql += R"sql(
      AND (step.argument_id IN reachable
           OR EXISTS (SELECT 1 FROM _result_uses WHERE producer = input.call_id)
           OR (walk.frames <> '' AND input.call_id IN _return_calls)))sql";
  }
  sql += R"sql(
    UNION ALL
    -- A returned formal or a library forwarder supplies this invocation's
    -- result. Unknown bodies can only supply a possible continuation.
    SELECT walk.origin_id, walk.parameter_id, -walk.argument_id, walk.hop,
           walk.visited, walk.breadcrumbs, walk.argument_path, walk.parent_chain,
           walk.callee_label, walk.frames,
           walk.possible OR (link.status = 'unresolved' AND input.call_id NOT IN _forwarders),
           NULL
    FROM walk
    CROSS JOIN arguments AS input ON input.id = walk.argument_id
    CROSS JOIN argument_links AS link ON link.argument_id = input.id
    WHERE (EXISTS (SELECT 1 FROM _result_uses WHERE producer = input.call_id)
           OR (walk.frames <> '' AND input.call_id IN _return_calls))
      AND (link.status = 'unresolved' OR
           (link.target_parameter_id IN _return_parameters
            AND instr(walk.visited, ',' || link.target_parameter_id || ',') = 0))
    UNION ALL
    -- Returning a call result resumes the caller, retaining the inner hops.
    SELECT walk.origin_id,
           CAST(substr(walk.visited, instr(substr(walk.visited, 2), ',') + 2) AS INTEGER),
           -CAST(walk.frames AS INTEGER), walk.hop,
           substr(walk.visited, instr(substr(walk.visited, 2), ',') + 1),
           walk.breadcrumbs, walk.argument_path, walk.parent_chain, walk.callee_label,
           substr(walk.frames, instr(walk.frames, ',') + 1), walk.possible, NULL
    FROM walk
    CROSS JOIN arguments AS input ON input.id = -walk.argument_id
    WHERE walk.frames <> '' AND input.call_id IN _return_calls
    UNION ALL
    SELECT walk.origin_id, walk.parameter_id, consumer.id, walk.hop + 1,
           walk.visited, walk.breadcrumbs || ' -> ' || file.path || ':' ||
           site.line || ':' || site.column || '[argument ' || consumer.position || ']',
           walk.argument_path || '/' || consumer.id,
           CASE WHEN walk.hop = 1 THEN walk.callee_label
                ELSE walk.parent_chain || ' → ' || walk.callee_label END,
           CASE WHEN length(site.callee) > 60 THEN substr(site.callee, 1, 59) || '…'
                ELSE substr(site.callee, 1, 60) END,
           walk.frames, walk.possible, use.rowid
    FROM walk
    CROSS JOIN arguments AS input ON input.id = -walk.argument_id
    CROSS JOIN _result_uses AS use ON use.producer = input.call_id
    CROSS JOIN arguments AS consumer ON consumer.id = use.consumer
    CROSS JOIN calls AS site ON site.id = consumer.call_id
    CROSS JOIN functions AS fn ON fn.id = site.function_id
    CROSS JOIN files AS file ON file.id = fn.file_id)sql";
  if (filter_callee) {
    sql += "\n    WHERE consumer.id IN reachable OR walk.frames <> ''";
  }
  sql += R"sql(
)
SELECT walk.hop, origin.path AS origin_path, origin.function_name AS origin_function,
       origin.line AS origin_line, origin.parameter_name AS origin_parameter,
       step_file.path, step_definition.name AS function_name,
       step_parameter.name AS parameter, coalesce(use.via, edge.via) AS via, step_call.callee,
       argument.position AS argument_position, argument.text AS argument,
       step_call.line AS call_line,
       target_file.path AS target_path, target_function.name AS target_function,
       target.name AS target_parameter, target.line AS target_line,
       CASE
           WHEN walk.possible THEN 'possible'
           WHEN link.status = 'unresolved' AND step_call.id IN _forwarders THEN 'forwarded'
           WHEN link.status != 'resolved' THEN link.status
           WHEN instr(walk.visited, ',' || link.target_parameter_id || ',') > 0 THEN 'cycle'
           WHEN target.id IN _return_parameters AND
                (EXISTS (SELECT 1 FROM _result_uses WHERE producer = step_call.id)
                 OR (walk.frames <> '' AND step_call.id IN _return_calls)) THEN 'returned'
           WHEN NOT EXISTS (
               SELECT 1 FROM _flow_edges WHERE parameter_id = target.id
           ) THEN 'terminal'
           ELSE 'resolved'
       END AS status,
       walk.breadcrumbs,
       step_call.preprocessor, origin.preprocessor AS origin_preprocessor,
       target.preprocessor AS target_preprocessor,
       coalesce(use.preprocessor, aliases.preprocessor) AS assignment_preprocessor,
       origin.id, origin.line, origin.column, step_call.column, walk.argument_path, walk.parent_chain,
       origin.parameter_line, origin.parameter_column, argument.line, argument.column, target.column,
       coalesce(use.positions, aliases.positions)
FROM walk
CROSS JOIN arguments AS argument ON argument.id = walk.argument_id
CROSS JOIN calls AS step_call ON step_call.id = argument.call_id
CROSS JOIN origin ON origin.id = walk.origin_id
CROSS JOIN parameters AS step_parameter ON step_parameter.id = walk.parameter_id
CROSS JOIN functions AS step_definition ON step_definition.id = step_parameter.function_id
CROSS JOIN files AS step_file ON step_file.id = step_definition.file_id
-- A composite-index lookup reads the single flow edge for this hop.
LEFT JOIN _flow_edges AS edge INDEXED BY flows_by_parameter
    ON walk.result_use IS NULL AND edge.parameter_id = walk.parameter_id
       AND edge.argument_id = walk.argument_id
LEFT JOIN _trace_alias_sites AS aliases ON edge.via <> '' AND aliases.flow_id = edge.rowid
LEFT JOIN _result_uses AS use ON use.rowid = walk.result_use
CROSS JOIN argument_links AS link ON link.argument_id = walk.argument_id
LEFT JOIN parameters AS target ON target.id = link.target_parameter_id
LEFT JOIN functions AS target_function ON target_function.id = target.function_id
LEFT JOIN files AS target_file ON target_file.id = target_function.file_id)sql";
  if (filter_callee) {
    sql += " WHERE step_call.callee = :callee";
  }
  sql += R"sql(
ORDER BY origin.path, origin.line, origin.column, origin.position, origin.id, walk.hop,
         step_file.path, step_call.line, step_call.column, argument.position, walk.breadcrumbs,
         walk.argument_id)sql";
  return sql;
}

constexpr std::string_view definitions_select = R"sql(
SELECT file.path, definition.line, definition.column, definition.end_line,
       definition.name AS function_name
)sql";

constexpr std::string_view definitions_from = R"sql(
FROM functions AS definition
JOIN files AS file ON file.id = definition.file_id
)sql";

constexpr std::string_view calls_select =
    "SELECT file.path, call.line, call.column, definition.name AS caller, call.callee\n";

constexpr std::string_view calls_by_symbol = R"sql(
FROM calls AS call
JOIN functions AS definition ON definition.id = call.function_id
JOIN files AS file ON file.id = definition.file_id
)sql";

constexpr std::string_view path_definitions_from = R"sql(
FROM files AS file
CROSS JOIN functions AS definition ON definition.file_id = file.id
)sql";

constexpr std::string_view path_calls_from = R"sql(
FROM files AS file
CROSS JOIN functions AS definition ON definition.file_id = file.id
CROSS JOIN calls AS call ON call.function_id = definition.id
)sql";

constexpr std::string_view definitions_order =
    " ORDER BY file.path, definition.line, definition.column, definition.id";
constexpr std::string_view calls_order = " ORDER BY file.path, call.line, call.column, call.id";
constexpr std::string_view definition_name = "definition.name = :name";
constexpr std::string_view callee_name = "call.callee = :name";

struct PathLookup {
  std::string_view select, by_symbol, by_path, predicate, path_predicate, probe, order;
};

std::string ordered_lookup(const PathLookup &lookup, bool limited) {
  // Start with a bounded scan in path order so SQLite can sort one file's
  // matches at a time. The remaining paths still use the symbol index.
  std::string sql = R"sql(WITH prefix_end AS (
    SELECT max(path) AS path FROM (SELECT path FROM files ORDER BY path LIMIT 1024)
),
first_paths AS (
)sql";
  sql += lookup.select;
  sql += lookup.by_path;
  sql += "WHERE ";
  sql += lookup.path_predicate;
  sql += " AND file.path <= (SELECT path FROM prefix_end)";
  sql += lookup.order;
  // Keep each half ordered as SQLite emits the left side of UNION ALL first.
  const auto branch_limit = limited ? " LIMIT :limit" : " LIMIT -1";
  sql += branch_limit;
  sql += R"sql(
),
remaining_paths AS (
)sql";
  sql += lookup.select;
  sql += lookup.by_symbol;
  sql += "WHERE ";
  sql += lookup.predicate;
  sql += " AND file.path > (SELECT path FROM prefix_end)";
  sql += lookup.order;
  sql += branch_limit;
  sql += "\n) SELECT * FROM first_paths UNION ALL SELECT * FROM remaining_paths";
  if (limited) {
    sql += " LIMIT :limit";
  }
  return sql;
}

struct LookupPlan {
  std::string sql, probe_sql, ordered_sql;
};

std::string symbol_lookup(const PathLookup &lookup, std::string_view order, bool limited) {
  std::string sql(lookup.select);
  sql += lookup.by_symbol;
  sql += "WHERE ";
  sql += lookup.predicate;
  sql += order;
  if (limited) {
    sql += " LIMIT :limit";
  }
  return sql;
}

LookupPlan make_plan(const PathLookup &lookup, bool limited) {
  LookupPlan query;
  query.sql = symbol_lookup(lookup, lookup.order, limited);
  // Estimate whether the first 1,024 paths can fill a page using only an
  // indexed probe, bounded even when both the repository and match set are huge.
  query.probe_sql = "SELECT 1 FROM ";
  query.probe_sql += lookup.probe;
  query.probe_sql +=
      " LIMIT 1 OFFSET min(32767, max(1023, (SELECT coalesce(sum(files), 0) FROM language_totals)";
  if (limited) {
    query.probe_sql += " * min(:limit, 1024) / 1024";
  }
  query.probe_sql += " - 1))";
  query.ordered_sql = ordered_lookup(lookup, limited);
  return query;
}

// Generate each SQL shape once. Only the bound values belong to the caller.
template <const PathLookup &Lookup>
TraceQuery unscoped_lookup(Bindings bindings, Builtin builtin) {
  static const auto standard = make_plan(Lookup, false);
  static const auto limited = make_plan(Lookup, true);
  const auto limit = bindings.find("limit");
  const auto &plan = limit == bindings.end() ? standard : limited;
  const bool empty = limit != bindings.end() && std::get<std::int64_t>(limit->second) == 0;
  TraceQuery result{plan.sql, std::move(bindings), builtin};
  if (!empty) {
    result.probe_sql = plan.probe_sql;
    result.ordered_sql = plan.ordered_sql;
  }
  return result;
}

constexpr auto definitions_lookup = PathLookup{
    definitions_select, definitions_from, path_definitions_from, definition_name, definition_name,
    "functions WHERE name = :name", definitions_order};
constexpr auto incoming_lookup = PathLookup{
    calls_select, calls_by_symbol, path_calls_from, callee_name, callee_name,
    "calls WHERE callee = :name", calls_order};
constexpr auto outgoing_lookup = PathLookup{
    calls_select, calls_by_symbol, path_calls_from, definition_name, definition_name,
    "functions WHERE name = :name", calls_order};

constexpr std::string_view definitions_file_id_order =
    " ORDER BY definition.file_id, definition.line, definition.column, definition.id";
constexpr std::string_view calls_file_id_order =
    " ORDER BY definition.file_id, call.line, call.column, call.id";

template <const PathLookup &Lookup, const std::string_view &Order>
TraceQuery lookup_by_file_id(Bindings bindings, Builtin builtin) {
  // The name index already groups matches by file_id. SQLite only has
  // to sort the matches within each file before returning them.
  static const auto standard = symbol_lookup(Lookup, Order, false);
  static const auto limited = symbol_lookup(Lookup, Order, true);
  return TraceQuery{bindings.count("limit") ? limited : standard, std::move(bindings), builtin};
}

constexpr std::string_view parameter_uses_select = R"sql(
SELECT file.path, use.line, use.column, definition.name AS function_name,
       parameter.name AS parameter, call.callee, argument.position AS argument_position, use.via
)sql";

constexpr std::string_view parameter_uses_from = R"sql(
FROM parameters AS parameter
JOIN parameter_uses AS use ON use.parameter_id = parameter.id
JOIN functions AS definition ON definition.id = parameter.function_id
JOIN files AS file ON file.id = definition.file_id
LEFT JOIN arguments AS argument ON argument.id = use.argument_id
LEFT JOIN calls AS call ON call.id = argument.call_id
)sql";

constexpr std::string_view path_parameter_uses_from = R"sql(
FROM files AS file
CROSS JOIN functions AS definition ON definition.file_id = file.id
CROSS JOIN parameters AS parameter ON parameter.function_id = definition.id
CROSS JOIN parameter_uses AS use ON use.parameter_id = parameter.id
LEFT JOIN arguments AS argument ON argument.id = use.argument_id
LEFT JOIN calls AS call ON call.id = argument.call_id
)sql";

// Unary + keeps the per-file parameter lookup on function_id for common names.
constexpr auto parameter_uses_lookup = PathLookup{
    parameter_uses_select, parameter_uses_from, path_parameter_uses_from,
    "parameter.name = :parameter", "+parameter.name = :parameter",
    "parameters WHERE name = :parameter",
    " ORDER BY file.path, use.line, use.column, definition.id, parameter.position"};

// The index loader inserts a file's functions together. Bound the callee
// lookup to that function ID range, then verify each matching call's file.
constexpr std::string_view call_file_range = R"sql(
WITH file_range AS (
    SELECT path, id,
           (SELECT min(id) FROM functions WHERE file_id = files.id) AS first_id,
           (SELECT max(id) FROM functions WHERE file_id = files.id) AS last_id
    FROM files WHERE path = :path
    LIMIT 1
)
)sql";

// LIMIT 1 keeps SQLite from flattening file_range, allowing the complete
// (callee, function_id) index range to be used for the call lookup. Unary +
// prevents SQLite from treating the function join as another constraint on
// the calls index and moving the range check to the later primary-key lookup.
constexpr std::string_view calls_to_file = R"sql(
FROM file_range AS file
CROSS JOIN calls AS call ON call.function_id BETWEEN file.first_id AND file.last_id
CROSS JOIN functions AS definition ON definition.id = +call.function_id
                                  AND definition.file_id = file.id
WHERE )sql";

constexpr auto overview_summary_sql = R"sql(
SELECT language, files, definitions, call_sites, files_with_parse_errors
FROM language_totals ORDER BY language)sql";

std::string read_navigation_path(Token token, const Bindings &parameters, std::string_view command) {
  auto path = read_text(token, parameters, command);
  if (path.empty() || path.find('\0') != std::string::npos) {
    throw QueryError(std::string(command) + " requires a nonempty path without null bytes.");
  }
  return path;
}

TraceQuery compile_overview(Lexer &lexer, const Bindings &parameters) {
  constexpr std::string_view command = "OVERVIEW";
  auto token = lexer.next();
  const bool summary = keyword(token, "SUMMARY");
  Bindings bindings;
  if (summary) {
    token = lexer.next();
  } else {
    if (keyword(token, "LANGUAGE")) {
      bindings.emplace("language", read_text(lexer.next(), parameters, command));
      token = lexer.next();
    }
    if (keyword(token, "FILE")) {
      bindings.emplace("path", read_navigation_path(lexer.next(), parameters, command));
      token = lexer.next();
    }
    if (keyword(token, "LIMIT")) {
      constexpr auto max = std::numeric_limits<std::int64_t>::max();
      bindings.emplace("limit", read_integer(lexer.next(), "LIMIT", 0, max, command));
      token = lexer.next();
      if (keyword(token, "OFFSET")) {
        bindings.emplace("offset", read_integer(lexer.next(), "OFFSET", 0, max, command));
        token = lexer.next();
      }
    }
  }
  if (!at_statement_end(lexer, token)) {
    throw QueryError("Expected " + std::string(overview_syntax) + " or OVERVIEW SUMMARY.");
  }
  if (summary) {
    return {overview_summary_sql, {}};
  }

  // The source-position index also orders definitions within each file.
  std::string sql = R"sql(
SELECT file.path, file.language, definition.line, definition.column, definition.name AS function_name,
       CASE WHEN definition.id IS NOT NULL THEN
           '(' || COALESCE((SELECT group_concat(name, ', ')
                            FROM (SELECT name FROM parameters
                                  WHERE function_id = definition.id ORDER BY position)), '') || ')'
       END AS parameters
FROM files AS file
LEFT JOIN functions AS definition INDEXED BY functions_by_file
       ON definition.file_id = file.id)sql";
  const bool match_language = bindings.count("language") != 0;
  if (match_language) {
    sql += " WHERE file.language = :language";
  }
  const bool match_path = bindings.count("path") != 0;
  const auto offset = bindings.find("offset");
  const bool seek_overview =
      !match_path && offset != bindings.end() && std::get<std::int64_t>(offset->second) > 0;
  if (match_path) {
    sql += match_language ? " AND file.path = :path" : " WHERE file.path = :path";
  } else if (seek_overview) {
    sql += match_language ? " AND " : " WHERE ";
    sql += "file.path >= coalesce((SELECT path FROM files WHERE id = :start_file), '')";
    bindings.emplace("start_file", std::int64_t{0});
  }
  // Include the file rowid for the non-unique language index. The path is already
  // unique, and SQLite can use the rowid to recognize the per-file ordering.
  sql += " ORDER BY file.path, file.id, definition.line, definition.column, definition.id";
  if (bindings.count("limit") != 0) {
    sql += " LIMIT :limit";
    if (bindings.count("offset") != 0) {
      sql += " OFFSET :offset";
    }
  }
  TraceQuery query{std::move(sql), std::move(bindings), Builtin::none, true};
  query.seek_overview = seek_overview;
  return query;
}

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
  if (!at_statement_end(lexer, next)) {
    throw QueryError("Unexpected input after LIFECYCLE. Use .help to see the supported clauses.");
  }
  return request;
}

std::optional<TraceQuery> compile_navigation(std::string_view input, const Bindings &parameters,
                                             bool file_ids_in_path_order) {
  Lexer lexer(input);
  const auto first = lexer.next();
  if (keyword(first, "OVERVIEW")) {
    return compile_overview(lexer, parameters);
  }

  const bool arithmetic = keyword(first, "ARITHMETIC");
  const bool definitions = keyword(first, "DEFINITIONS");
  std::string_view command = "DEFINITIONS";
  bool calls_from = false;
  if (arithmetic) {
    command = "ARITHMETIC";
  } else if (!definitions) {
    if (!keyword(first, "CALLS") && !keyword(first, "CALL")) {
      return std::nullopt;
    }
    const auto direction = lexer.next();
    calls_from = keyword(direction, "FROM");
    if (!calls_from && !keyword(direction, "TO")) {
      throw QueryError("Expected CALLS TO or CALLS FROM.");
    }
    command = calls_from ? "CALLS FROM" : "CALLS TO";
  }

  Bindings bindings;
  if (!arithmetic) {
    bindings.emplace("name", read_text(lexer.next(), parameters, command));
  }
  auto token = lexer.next();
  if (keyword(token, "FILE")) {
    bindings.emplace("path", read_navigation_path(lexer.next(), parameters, command));
    token = lexer.next();
  }
  if (keyword(token, "LIMIT")) {
    bindings.emplace(
        "limit", read_integer(lexer.next(), "LIMIT", 0, std::numeric_limits<std::int64_t>::max(),
                              command));
    token = lexer.next();
  }
  if (!at_statement_end(lexer, token)) {
    throw QueryError("Expected " + std::string(command) + (arithmetic ? "" : " value") +
                     " [FILE value] [LIMIT n].");
  }
  if (arithmetic) {
    std::string sql = R"sql(
SELECT file.path, site.line, site.column, definition.name AS function_name,
       site.kind, site.operation, site.expression
FROM rust_arithmetic AS site
JOIN files AS file ON file.id = site.file_id
LEFT JOIN functions AS definition ON definition.id = site.function_id)sql";
    if (bindings.count("path")) {
      sql += " WHERE file.path = :path";
    }
    sql += " ORDER BY file.path, site.line, site.column";
    if (bindings.count("limit")) {
      sql += " LIMIT :limit";
    }
    return TraceQuery{std::move(sql), std::move(bindings), Builtin::arithmetic};
  }

  const auto &lookup = definitions ? definitions_lookup
                                   : calls_from ? outgoing_lookup : incoming_lookup;
  const auto builtin = definitions ? Builtin::definitions
                                   : calls_from ? Builtin::calls_from : Builtin::calls_to;
  const bool limited = bindings.count("limit") != 0;
  if (bindings.count("path") == 0) {
    if (file_ids_in_path_order && definitions) {
      return lookup_by_file_id<definitions_lookup, definitions_file_id_order>(std::move(bindings),
                                                                            builtin);
    }
    if (file_ids_in_path_order && calls_from) {
      return lookup_by_file_id<outgoing_lookup, calls_file_id_order>(std::move(bindings), builtin);
    }
    if (definitions) {
      return unscoped_lookup<definitions_lookup>(std::move(bindings), builtin);
    }
    return calls_from ? unscoped_lookup<outgoing_lookup>(std::move(bindings), builtin)
                      : unscoped_lookup<incoming_lookup>(std::move(bindings), builtin);
  }

  std::string sql;
  const bool scope_callee = !definitions && !calls_from;
  if (scope_callee) {
    sql = call_file_range;
  }
  sql += lookup.select;
  if (scope_callee) {
    sql += calls_to_file;
    sql += lookup.predicate;
  } else {
    sql += lookup.by_symbol;
    sql += "WHERE ";
    sql += lookup.predicate;
    sql += " AND file.path = :path";
  }
  sql += lookup.order;
  if (limited) {
    sql += " LIMIT :limit";
  }
  return TraceQuery{std::move(sql), std::move(bindings), builtin};
}

TraceQuery compile_parameter_trace(std::int64_t id) {
  Bindings bindings{{"id", id}};
  return {trace_sql(bindings), std::move(bindings), Builtin::trace};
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

  if (!at_statement_end(lexer, token)) {
    throw QueryError("Expected " + std::string(syntax) + ".");
  }

  return TraceQuery{trace_sql(bindings), std::move(bindings), Builtin::trace};
}

std::optional<TraceQuery> compile_locate(std::string_view input, const Bindings &parameters) {
  Lexer lexer(input);
  if (!keyword(lexer.next(), "LOCATE")) {
    return std::nullopt;
  }

  const auto value_token = lexer.next();
  auto value = read_text(value_token, parameters, "LOCATE");
  auto token = lexer.next();
  if (!keyword(token, "LINE")) {
    if (!at_statement_end(lexer, token)) {
      throw QueryError("Expected " + std::string(locate_syntax) + ".");
    }
    if (value_token.kind == Kind::text && !value.empty() && value.front() == ':') {
      value.erase(0, 1);
    }
    if (value.empty() || value.find('\0') != std::string::npos) {
      throw QueryError("LOCATE requires a nonempty parameter name without null bytes.");
    }
    return unscoped_lookup<parameter_uses_lookup>({{"parameter", std::move(value)}},
                                                  Builtin::locate);
  }
  if (value.empty() || value.find('\0') != std::string::npos) {
    throw QueryError("LOCATE requires a nonempty path without null bytes.");
  }
  Bindings bindings{{"path", std::move(value)}};
  bindings.emplace("line", read_integer(lexer.next(), "LINE", 1,
                                        std::numeric_limits<std::int64_t>::max(), "LOCATE"));
  if (!at_statement_end(lexer, lexer.next())) {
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
                    std::move(bindings), Builtin::locate};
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
  if (!at_statement_end(lexer, lexer.next()) || name.empty() || name.size() > 256 ||
      name.find_first_not_of(" \t\n\r\f\v") == std::string::npos ||
      name.find('\0') != std::string::npos) {
    throw QueryError("DANGEROUS expects one API name of 1 to 256 bytes, e.g. DANGEROUS 'strcpy'.");
  }
  return api_reference(name);
}
} // namespace sq
