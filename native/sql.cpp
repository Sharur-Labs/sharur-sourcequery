#include "sql.hpp"

#include "completion.hpp"
#include "flow.hpp"
#include "graph.hpp"
#include "graph_query.hpp"
#include "query_lexer.hpp"
#include "parser.hpp"
#include "trace.hpp"
#include "varint.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <utility>

namespace sq {
namespace {
constexpr const char *index_schema = R"sql(CREATE TABLE files (
    id INTEGER PRIMARY KEY,
    path TEXT NOT NULL UNIQUE,
    language TEXT NOT NULL,
    has_errors INTEGER NOT NULL
);

CREATE TABLE language_totals (
    language TEXT PRIMARY KEY,
    files INTEGER NOT NULL,
    definitions INTEGER NOT NULL,
    call_sites INTEGER NOT NULL,
    files_with_parse_errors INTEGER NOT NULL
);

CREATE TABLE functions (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    name TEXT NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    end_line INTEGER NOT NULL,
    preprocessor TEXT NOT NULL,
    in_unsafe INTEGER NOT NULL,
    return_kind TEXT NOT NULL
);

CREATE TABLE parameters (
    id INTEGER PRIMARY KEY,
    function_id INTEGER NOT NULL REFERENCES functions(id),
    name TEXT NOT NULL,
    position INTEGER NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    preprocessor TEXT NOT NULL,
    UNIQUE (function_id, position)
);

CREATE TABLE calls (
    id INTEGER PRIMARY KEY,
    function_id INTEGER NOT NULL REFERENCES functions(id),
    callee TEXT NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    preprocessor TEXT NOT NULL,
    in_unsafe INTEGER NOT NULL,
    boundary_sink INTEGER NOT NULL,
    import_path TEXT NOT NULL,
    qualified_name TEXT NOT NULL,
    string_comparison TEXT NOT NULL,
    dispatch_kind TEXT NOT NULL,
    dispatch_target TEXT NOT NULL
);

CREATE TABLE arguments (
    id INTEGER PRIMARY KEY,
    call_id INTEGER NOT NULL REFERENCES calls(id),
    text TEXT NOT NULL,
    position INTEGER NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    offset INTEGER NOT NULL,
    keyword_key TEXT NOT NULL,
    splat TEXT NOT NULL,
    UNIQUE (call_id, position)
);

CREATE TABLE assignments (
    id INTEGER PRIMARY KEY,
    function_id INTEGER NOT NULL REFERENCES functions(id),
    name TEXT NOT NULL,
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    offset INTEGER NOT NULL,
    preprocessor TEXT NOT NULL
);

CREATE TABLE python_defaults (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    parameter TEXT,
    expression TEXT,
    mutable_literal INTEGER NOT NULL,
    depends_callable TEXT
);

CREATE TABLE python_decorators (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    expression TEXT
);

CREATE TABLE annotations (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    enclosing_type TEXT,
    level TEXT,
    method_name TEXT,
    name TEXT,
    arguments TEXT
);

CREATE TABLE bracket_sites (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    object TEXT,
    key TEXT,
    non_literal INTEGER NOT NULL,
    factory TEXT
);

CREATE TABLE property_reads (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    name TEXT,
    kind TEXT
);

CREATE TABLE jsx_bindings (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    name TEXT,
    expression TEXT,
    is_spread INTEGER NOT NULL
);

CREATE TABLE go_slices (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    operand TEXT,
    low TEXT,
    high TEXT,
    max TEXT,
    is_full INTEGER NOT NULL
);

CREATE TABLE go_spawns (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    captures TEXT
);

CREATE TABLE controller_macros (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    enclosing_class TEXT,
    macro TEXT,
    callback TEXT,
    only_actions TEXT,
    except_actions TEXT
);

CREATE TABLE rust_arithmetic (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    kind TEXT,
    operation TEXT,
    expression TEXT
);

CREATE TABLE rust_blocks (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    in_unsafe INTEGER NOT NULL
);

CREATE TABLE expressions (
    id INTEGER PRIMARY KEY,
    file_id INTEGER NOT NULL REFERENCES files(id),
    function_id INTEGER REFERENCES functions(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    kind TEXT,
    expression TEXT
);

CREATE TABLE argument_links (
    argument_id INTEGER PRIMARY KEY REFERENCES arguments(id),
    target_parameter_id INTEGER REFERENCES parameters(id),
    status TEXT NOT NULL
);

CREATE TABLE _flow_edges (
    parameter_id INTEGER NOT NULL REFERENCES parameters(id),
    argument_id INTEGER NOT NULL REFERENCES arguments(id),
    via TEXT NOT NULL
);

CREATE TABLE parameter_uses (
    parameter_id INTEGER NOT NULL REFERENCES parameters(id),
    argument_id INTEGER REFERENCES arguments(id),
    line INTEGER NOT NULL,
    column INTEGER NOT NULL,
    via TEXT NOT NULL
);

CREATE VIEW flows AS
SELECT
    files.path,
    files.language,
    functions.name AS function_name,
    functions.line AS function_line,
    parameters.name AS parameter,
    parameters.position AS parameter_position,
    calls.callee,
    calls.line AS call_line,
    arguments.text AS argument,
    arguments.position AS argument_position,
    _flow_edges.via,
    files.id AS file_id,
    functions.id AS function_id,
    parameters.id AS parameter_id,
    calls.id AS call_id,
    arguments.id AS argument_id
FROM _flow_edges
JOIN parameters ON parameters.id = _flow_edges.parameter_id
JOIN arguments ON arguments.id = _flow_edges.argument_id
JOIN calls ON calls.id = arguments.call_id
JOIN functions ON functions.id = parameters.function_id
              AND functions.id = calls.function_id
JOIN files ON files.id = functions.file_id;)sql";

constexpr const char *indexes = R"sql(
CREATE INDEX files_by_language ON files(language, path);
CREATE INDEX functions_by_file ON functions(file_id, line, column);
CREATE INDEX functions_by_file_end ON functions(file_id, end_line);
CREATE INDEX functions_by_name ON functions(name, file_id);
CREATE INDEX annotations_by_type ON annotations(enclosing_type, level);
CREATE INDEX macros_by_class ON controller_macros(enclosing_class);
CREATE INDEX arithmetic_by_file ON rust_arithmetic(file_id, line, column);
CREATE INDEX assignments_by_function ON assignments(function_id, line, column);
CREATE INDEX parameters_by_name ON parameters(name);
CREATE INDEX calls_by_function ON calls(function_id, line);
CREATE INDEX calls_by_callee ON calls(callee, function_id);
CREATE INDEX argument_links_by_target ON argument_links(target_parameter_id);
CREATE INDEX flows_by_parameter ON _flow_edges(parameter_id, argument_id);
CREATE INDEX flows_by_argument ON _flow_edges(argument_id);
CREATE INDEX parameter_uses_by_parameter ON parameter_uses(parameter_id);
)sql";

constexpr const char *call_graph_schema = R"sql(
CREATE TABLE _call_targets (
    call_id INTEGER PRIMARY KEY REFERENCES calls(id),
    target_function_id INTEGER REFERENCES functions(id),
    status TEXT NOT NULL
);
)sql";

constexpr const char *call_graph_indexes = R"sql(
CREATE INDEX _call_targets_by_function ON _call_targets(target_function_id)
WHERE target_function_id IS NOT NULL;
)sql";

constexpr std::size_t max_rows = 1'000;
constexpr std::size_t max_result_bytes = std::size_t{8} * 1024 * 1024;
constexpr int max_value_bytes = 4 * 1024 * 1024;
// Keep enough UTF-8 bytes for the tree's 120-character preview.
constexpr int trace_caller_preview_bytes = 4 * 120;
constexpr int step_interval = 1'000;
constexpr int max_step_checks = 10'000;
constexpr auto query_seconds = std::chrono::seconds(2);

using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
using StatementCache = std::map<std::string, Statement, std::less<>>;

[[noreturn]] void fail(sqlite3 *db, int code) {
  if (code == SQLITE_INTERRUPT) {
    throw QueryError("Query exceeded the SQLite execution budget.");
  }
  const std::string message = db != nullptr ? sqlite3_errmsg(db) : sqlite3_errstr(code);
  if (code == SQLITE_AUTH || message.find("not authorized") != std::string::npos) {
    throw QueryError("Only read-only queries are allowed.");
  }
  throw QueryError(message == "not an error" ? sqlite3_errstr(code) : message);
}

void check(sqlite3 *db, int code) {
  if (code != SQLITE_OK) {
    fail(db, code);
  }
}

void execute(sqlite3 *db, const char *sql) {
  check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}

void create_indexes(sqlite3 *db, const char *sql, const std::function<bool()> &cancelled) {
  if (!cancelled) {
    execute(db, sql);
    return;
  }
  detail::check_cancelled(cancelled);
  struct Progress {
    const std::function<bool()> &cancelled;
    std::exception_ptr error;
  } progress{cancelled, {}};
  const auto stop = [](void *data) noexcept -> int {
    auto &progress = *static_cast<Progress *>(data);
    try {
      return progress.cancelled();
    } catch (...) {
      progress.error = std::current_exception();
      return 1;
    }
  };
  sqlite3_progress_handler(db, step_interval, stop, &progress);
  const int code = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
  sqlite3_progress_handler(db, 0, nullptr, nullptr);
  if (progress.error) {
    std::rethrow_exception(progress.error);
  }
  if (code == SQLITE_INTERRUPT) {
    throw DiscoveryCancelled();
  }
  check(db, code);
}

Statement prepare(sqlite3 *db, std::string_view sql, const char **tail = nullptr) {
  sqlite3_stmt *raw = nullptr;
  const int code = sqlite3_prepare_v2(db, sql.data(), static_cast<int>(sql.size()), &raw, tail);
  Statement statement(raw, sqlite3_finalize);
  check(db, code);
  return statement;
}

void bind_value(sqlite3_stmt *statement, int column, int value) {
  check(sqlite3_db_handle(statement), sqlite3_bind_int(statement, column, value));
}

void bind_value(sqlite3_stmt *statement, int column, std::int64_t value) {
  check(sqlite3_db_handle(statement), sqlite3_bind_int64(statement, column, value));
}

void bind_value(sqlite3_stmt *statement, int column, double value) {
  check(sqlite3_db_handle(statement), sqlite3_bind_double(statement, column, value));
}

void bind_value(sqlite3_stmt *statement, int column, std::monostate /*value*/) {
  check(sqlite3_db_handle(statement), sqlite3_bind_null(statement, column));
}

void bind_value(sqlite3_stmt *statement, int column, std::string_view value) {
  const auto *text = value.empty() ? "" : value.data();
  check(sqlite3_db_handle(statement),
        sqlite3_bind_text64(statement, column, text, value.size(), SQLITE_TRANSIENT, SQLITE_UTF8));
}

void bind_value(sqlite3_stmt *statement, int column, const Blob &value) {
  const int code = value.empty() ? sqlite3_bind_zeroblob(statement, column, 0)
                                 : sqlite3_bind_blob64(statement, column, value.data(),
                                                       value.size(), SQLITE_TRANSIENT);
  check(sqlite3_db_handle(statement), code);
}

template <typename... Values>
std::int64_t insert(sqlite3_stmt *statement, const Values &...values) {
  int column = 1;
  (bind_value(statement, column++, values), ...);
  auto *db = sqlite3_db_handle(statement);
  const int code = sqlite3_step(statement);
  if (code != SQLITE_DONE) {
    fail(db, code);
  }
  check(db, sqlite3_reset(statement));
  return sqlite3_last_insert_rowid(db);
}

std::string alias_path(const std::vector<const Assignment *> &assignments, Blob &sites,
                       std::string &guards) {
  guards.clear();
  std::string path;
  sites.clear();
  for (const auto *assignment : assignments) {
    if (!path.empty()) {
      path += " -> ";
    }
    path += assignment->name;
    if (!assignment->preprocessor.empty()) {
      if (!guards.empty()) {
        guards += "; ";
      }
      guards += assignment->name + " at " + std::to_string(assignment->line) + ":" +
                std::to_string(assignment->column) + " " + assignment->preprocessor;
    }
    std::array<char, 2 * detail::max_varint_bytes> position{};
    auto *end = detail::encode_varint(position.data(), static_cast<std::uint32_t>(assignment->line));
    end = detail::encode_varint(end, static_cast<std::uint32_t>(assignment->column));
    sites.insert(sites.end(), position.data(), end);
  }
  return path;
}

struct ParameterRows {
  const Parameter *begin;
  std::size_t size;
  std::int64_t first_id;
};

bool contains_parameter(const ParameterRows &span, const Parameter *parameter) {
  const std::less<> before;
  return !before(parameter, span.begin) && before(parameter, span.begin + span.size);
}

const ParameterRows &parameter_rows(const std::vector<ParameterRows> &rows,
                                     const Parameter *target) {
  const auto next = std::upper_bound(rows.begin(), rows.end(), target,
                                    [](const Parameter *parameter, const ParameterRows &span) {
                                      return std::less<>{}(parameter, span.begin);
                                    });
  if (next == rows.begin() || !contains_parameter(*(next - 1), target)) {
    throw QueryError("Missing target parameter in the index.");
  }
  return *(next - 1);
}

void load_index(sqlite3 *db, std::vector<SourceFile> &files,
                const std::function<bool()> &cancelled, CallGraphIndex call_graph) {
  struct Counts {
    std::int64_t files = 0, definitions = 0, calls = 0, partial = 0;
  };
  std::map<std::string, Counts> totals;
  const auto add_file =
      prepare(db, "INSERT INTO files(path, language, has_errors) VALUES (?, ?, ?)");
  const auto add_function = prepare(db, "INSERT INTO functions VALUES(NULL,?,?,?,?,?,?,?,?)");
  const auto add_parameter = prepare(db, "INSERT INTO parameters VALUES(NULL,?,?,?,?,?,?)");
  const auto add_call = prepare(db, "INSERT INTO calls VALUES(NULL,?,?,?,?,?,?,?,?,?,?,?,?)");
  const auto add_argument = prepare(db, "INSERT INTO arguments VALUES(NULL,?,?,?,?,?,?,?,?)");
  const auto add_assignment = prepare(db, "INSERT INTO assignments VALUES(NULL,?,?,?,?,?,?)");
  // Prepare a statement on first use. Only these fixed identifiers can be
  // interpolated into SQL, including when rows came from a disk cache.
  constexpr std::string_view tables[] = {
      "python_defaults", "python_decorators", "annotations", "bracket_sites",
      "property_reads", "jsx_bindings", "go_slices", "go_spawns",
      "controller_macros", "rust_arithmetic", "rust_blocks", "expressions"};
  std::map<std::string, Statement> facts;
  std::int64_t function_count = 0;
  const auto add_flow =
      prepare(db, "INSERT INTO _flow_edges(parameter_id, argument_id, via) VALUES (?, ?, ?)");
  const auto add_return_parameter = prepare(db, "INSERT OR IGNORE INTO _return_parameters VALUES (?)");
  const auto add_return_call = prepare(db, "INSERT OR IGNORE INTO _return_calls VALUES (?)");
  const auto add_forwarder = prepare(db, "INSERT INTO _forwarders VALUES (?)");
  const auto add_consumer = prepare(db, "INSERT INTO _result_uses VALUES (?, ?, ?, ?, ?)");
  const auto add_alias_sites = prepare(db, "INSERT INTO _trace_alias_sites VALUES (?, ?, ?)");
  const auto add_use = prepare(db, "INSERT INTO parameter_uses(parameter_id, argument_id, line, "
                                   "column, via) VALUES (?, ?, ?, ?, ?)");
  const auto add_link = prepare(
      db, "INSERT INTO argument_links(argument_id, target_parameter_id, status) VALUES (?, ?, ?)");
  // Parameters belonging to one function occupy consecutive rows. Retain one
  // row range per function for cross-file targets, including sparse positions.
  std::vector<ParameterRows> parameter_ids;
  // The desktop graph also needs IDs for target functions without parameters.
  std::unordered_map<const Function *, std::int64_t> function_ids;
  // Calls and arguments are streamed in insertion order. Only local flows
  // need a reverse lookup for individual arguments.
  std::int64_t call_count = 0;
  std::int64_t parameter_count = 0;
  std::int64_t argument_count = 0;
  Blob alias_sites;
  std::string alias_guards;

  for (auto &file : files) {
    detail::check_cancelled(cancelled);
    auto &count = totals[file.language];
    ++count.files;
    count.partial += file.has_errors ? 1 : 0;
    count.definitions += static_cast<std::int64_t>(file.functions.size());
    const auto file_id = insert(add_file.get(), file.path, file.language, file.has_errors);
    const auto previous_functions = function_count;
    for (auto &function : file.functions) {
      detail::check_cancelled(cancelled);
      std::unordered_map<const Argument *, std::int64_t> argument_ids;
      count.calls += static_cast<std::int64_t>(function.calls.size());
      const auto function_id = insert(add_function.get(), file_id, function.name, function.line,
                                      function.column, function.end_line, function.preprocessor,
                                      function.in_unsafe, function.return_kind);
      if (function_id != ++function_count) {
        throw QueryError("Unexpected function index order.");
      }
      for (const auto &assignment : function.assignments) {
        detail::check_cancelled(cancelled);
        insert(add_assignment.get(), function_id, assignment.name, assignment.line, assignment.column,
               std::int64_t(assignment.offset), assignment.preprocessor);
      }
      if (call_graph == CallGraphIndex::enabled) {
        function_ids.emplace(&function, function_id);
      }
      const auto first_parameter_id = parameter_count + 1;
      for (const auto &parameter : function.parameters) {
        detail::check_cancelled(cancelled);
        const auto id = insert(add_parameter.get(), function_id, parameter.name, parameter.position,
                               parameter.line, parameter.column, parameter.preprocessor);
        if (id != ++parameter_count) {
          throw QueryError("Unexpected parameter index order.");
        }
      }
      const auto *const parameters = function.parameters.data();
      if (!function.parameters.empty()) {
        parameter_ids.push_back({parameters, function.parameters.size(), first_parameter_id});
      }
      const auto prior_arguments = argument_count;
      const auto prior_calls = call_count;
      for (auto &call : function.calls) {
        detail::check_cancelled(cancelled);
        const auto call_id =
            insert(add_call.get(), function_id, call.callee, call.line, call.column,
                   call.preprocessor, call.in_unsafe, call.boundary_sink, call.import_path,
                   (file.language == "java" || file.language == "csharp")
                       ? std::string_view(call.callee) : std::string_view{},
                   call.string_comparison, call.dispatch_kind, call.dispatch_target);
        if (call_id != ++call_count) {
          throw QueryError("Unexpected call index order.");
        }
        if (forwards_argument(file, call)) {
          insert(add_forwarder.get(), call_id);
        }
        for (auto &argument : call.arguments) {
          detail::check_cancelled(cancelled);
          const auto text = file.argument_source && argument.original_text_length != 0
                                ? std::string_view(*file.argument_source)
                                      .substr(argument.offset, argument.original_text_length)
                                : std::string_view(argument.text);
          const auto id =
              insert(add_argument.get(), call_id, text, argument.position, argument.line,
                     argument.column, static_cast<std::int64_t>(argument.offset),
                     argument.keyword_key, argument.splat);
          if (id != ++argument_count) {
            throw QueryError("Unexpected argument index order.");
          }
          argument_ids.emplace(&argument, id);
          retain_argument_prefix(argument);
        }
      }
      visit_flows(function, [&](const Parameter &parameter, const Argument &argument,
                                const std::vector<const Assignment *> &assignments) {
        detail::check_cancelled(cancelled);
        const auto parameter_id = first_parameter_id + (&parameter - parameters);
        const auto via = alias_path(assignments, alias_sites, alias_guards);
        const auto flow_id = insert(add_flow.get(), parameter_id, argument_ids.at(&argument), via);
        if (!alias_sites.empty()) {
          insert(add_alias_sites.get(), flow_id, alias_sites, alias_guards);
        }
      }, cancelled, [&](const Parameter *parameter, const Call *producer,
                        const Argument *consumer, const std::vector<const Assignment *> &aliases) {
        if (parameter) {
          insert(add_return_parameter.get(), first_parameter_id + (parameter - parameters));
          return;
        }
        const auto call_id = prior_calls + 1 + (producer - function.calls.data());
        if (!consumer) {
          insert(add_return_call.get(), call_id);
          return;
        }
        const auto via = alias_path(aliases, alias_sites, alias_guards);
        insert(add_consumer.get(), call_id, argument_ids.at(consumer), via, alias_sites, alias_guards);
      });
      // Materialize one path at a time. A long series of assignments can
      // have many shared prefixes and quadratic total path text.
      std::vector<std::uint32_t> path;
      std::string via;
      function.parameter_uses.for_each([&](const ParameterUse &use) {
        detail::check_cancelled(cancelled);
        if (use.parameter >= function.parameters.size() ||
            use.argument > argument_count - prior_arguments) {
          throw QueryError("Invalid parameter use in the index.");
        }
        const auto parameter_id = first_parameter_id + use.parameter;
        path.clear();
        for (auto id = use.alias; id != 0;) {
          detail::check_cancelled(cancelled);
          const auto &step = function.parameter_use_aliases.at(id - 1);
          if (step.previous >= id) {
            throw QueryError("Invalid parameter alias in the index.");
          }
          path.push_back(step.assignment);
          id = step.previous;
        }
        via.clear();
        for (auto item = path.rbegin(); item != path.rend(); ++item) {
          if (!via.empty()) {
            via += " -> ";
          }
          via += function.assignments.at(*item).name;
        }
        if (use.argument != 0) {
          insert(add_use.get(), parameter_id, prior_arguments + use.argument, use.line, use.column,
                 via);
        } else {
          insert(add_use.get(), parameter_id, std::monostate{}, use.line, use.column, via);
        }
      });
      // The SQL table owns these facts. Lazy lifecycle construction only needs
      // the remaining syntax records.
      function.parameter_uses = {};
      std::vector<ParameterAlias>().swap(function.parameter_use_aliases);
    }
    for (const auto &row : file.facts) {
      detail::check_cancelled(cancelled);
      auto entry = facts.find(row.table);
      if (entry == facts.end()) {
        if (std::find(std::begin(tables), std::end(tables), row.table) == std::end(tables)) {
          throw QueryError("Unknown syntax table.");
        }
        std::string sql = "INSERT INTO " + row.table + " VALUES(NULL,?,?,?,?";
        for (std::size_t i = 0; i < row.fields.size(); ++i) {
          sql += ",?";
        }
        entry = facts.emplace(row.table, prepare(db, sql + ")")).first;
      }
      if (row.owner > file.functions.size() ||
          sqlite3_bind_parameter_count(entry->second.get()) != int(row.fields.size()) + 4) {
        throw QueryError("Invalid syntax record.");
      }
      auto *stmt = entry->second.get();
      bind_value(stmt, 1, file_id);
      if (row.owner) {
        bind_value(stmt, 2, previous_functions + row.owner);
      } else {
        bind_value(stmt, 2, std::monostate{});
      }
      bind_value(stmt, 3, row.line);
      bind_value(stmt, 4, row.column);
      int column = 5;
      for (const auto &value : row.fields) {
        if (value) {
          bind_value(stmt, column++, *value);
        } else {
          bind_value(stmt, column++, std::monostate{});
        }
      }
      insert(stmt);
    }
    std::vector<SyntaxFact>().swap(file.facts);
    file.argument_source.reset();
  }

  const auto add_totals = prepare(db, "INSERT INTO language_totals VALUES (?, ?, ?, ?, ?)");
  for (const auto &[language, count] : totals) {
    detail::check_cancelled(cancelled);
    insert(add_totals.get(), language, count.files, count.definitions, count.calls, count.partial);
  }

  std::sort(parameter_ids.begin(), parameter_ids.end(),
            [](const ParameterRows &left, const ParameterRows &right) {
              return std::less<>{}(left.begin, right.begin);
            });
  std::int64_t argument_id = 0;
  const ParameterRows *target_rows = nullptr;
  std::int64_t call_id = 0;
  Statement add_call_target(nullptr, sqlite3_finalize);
  CallTargetVisitor visit_target;
  if (call_graph == CallGraphIndex::enabled) {
    add_call_target = prepare(db, "INSERT INTO _call_targets VALUES (?, ?, ?)");
    visit_target = [&](const Call &, const CallResolution &resolution) {
      ++call_id;
      if (resolution.function != nullptr) {
        insert(add_call_target.get(), call_id, function_ids.at(resolution.function),
               resolution.status);
      } else {
        insert(add_call_target.get(), call_id, std::monostate{}, resolution.status);
      }
    };
  }
  visit_links(files, [&](const Link &link) {
    detail::check_cancelled(cancelled);
    ++argument_id;
    if (link.target != nullptr) {
      if (target_rows == nullptr || !contains_parameter(*target_rows, link.target)) {
        target_rows = &parameter_rows(parameter_ids, link.target);
      }
      const auto target_id = target_rows->first_id + (link.target - target_rows->begin);
      insert(add_link.get(), argument_id, target_id, link.status);
    } else {
      insert(add_link.get(), argument_id, std::monostate{}, link.status);
    }
  }, visit_target, cancelled);
  if (argument_count != argument_id) {
    throw QueryError("Incomplete argument index.");
  }
  if (call_graph == CallGraphIndex::enabled && call_count != call_id) {
    throw QueryError("Incomplete call target index.");
  }
}

int authorize(void * /*context*/, int action, const char * /*first*/, const char *detail,
              const char * /*database*/, const char * /*trigger*/) {
  switch (action) {
  case SQLITE_SELECT:
  case SQLITE_READ:
  case SQLITE_RECURSIVE:
    return SQLITE_OK;
  case SQLITE_FUNCTION:
    return detail != nullptr && sqlite3_stricmp(detail, "load_extension") == 0 ? SQLITE_DENY
                                                                               : SQLITE_OK;
  default:
    return SQLITE_DENY;
  }
}

class ProgressBudget {
public:
  explicit ProgressBudget(sqlite3 *db) : db_(db) {
    sqlite3_progress_handler(db_, step_interval, should_stop, this);
  }
  ~ProgressBudget() { sqlite3_progress_handler(db_, 0, nullptr, nullptr); }
  ProgressBudget(const ProgressBudget &) = delete;
  ProgressBudget &operator=(const ProgressBudget &) = delete;
  ProgressBudget(ProgressBudget &&) = delete;
  ProgressBudget &operator=(ProgressBudget &&) = delete;

private:
  using Clock = std::chrono::steady_clock;

  static int should_stop(void *state) {
    auto &budget = *static_cast<ProgressBudget *>(state);
    return static_cast<int>(++budget.checks_ >= max_step_checks ||
                            Clock::now() >= budget.deadline_);
  }

  sqlite3 *db_;
  Clock::time_point deadline_ = Clock::now() + query_seconds;
  int checks_ = 0;
};

class IndexedValueLimit {
public:
  explicit IndexedValueLimit(sqlite3 *db)
      : db_(db),
        previous_(sqlite3_limit(db, SQLITE_LIMIT_LENGTH, std::numeric_limits<int>::max())) {}
  ~IndexedValueLimit() { sqlite3_limit(db_, SQLITE_LIMIT_LENGTH, previous_); }
  IndexedValueLimit(const IndexedValueLimit &) = delete;
  IndexedValueLimit &operator=(const IndexedValueLimit &) = delete;
  IndexedValueLimit(IndexedValueLimit &&) = delete;
  IndexedValueLimit &operator=(IndexedValueLimit &&) = delete;

private:
  sqlite3 *db_;
  int previous_;
};

void bind_parameters(sqlite3_stmt *statement, const Bindings &parameters) {
  const int count = sqlite3_bind_parameter_count(statement);
  for (int column = 1; column <= count; ++column) {
    const char *key = sqlite3_bind_parameter_name(statement, column);
    if (key == nullptr || (*key != ':' && *key != '$' && *key != '@')) {
      throw QueryError("Use named parameters such as :name.");
    }
    const auto parameter = parameters.find(key + 1);
    if (parameter == parameters.end()) {
      throw QueryError("No value supplied for " + std::string(key) + ".");
    }
    std::visit([&](const auto &value) { bind_value(statement, column, value); }, parameter->second);
  }
}

Value read_value(sqlite3_stmt *statement, int column) {
  switch (sqlite3_column_type(statement, column)) {
  case SQLITE_INTEGER:
    return static_cast<std::int64_t>(sqlite3_column_int64(statement, column));
  case SQLITE_FLOAT:
    return sqlite3_column_double(statement, column);
  case SQLITE_TEXT: {
    const void *text = sqlite3_column_text(statement, column);
    if (text == nullptr) {
      fail(sqlite3_db_handle(statement), SQLITE_NOMEM);
    }
    const auto size = static_cast<std::size_t>(sqlite3_column_bytes(statement, column));
    return std::string(static_cast<const char *>(text), size);
  }
  case SQLITE_BLOB: {
    const auto *blob = static_cast<const unsigned char *>(sqlite3_column_blob(statement, column));
    const auto size = static_cast<std::size_t>(sqlite3_column_bytes(statement, column));
    return size == 0 ? Blob{} : Blob(blob, blob + size);
  }
  default:
    return std::monostate{};
  }
}

std::size_t value_size(sqlite3_stmt *statement, int column) {
  const int type = sqlite3_column_type(statement, column);
  if (type == SQLITE_TEXT || type == SQLITE_BLOB) {
    return static_cast<std::size_t>(sqlite3_column_bytes(statement, column));
  }
  return 8;
}

constexpr int trace_columns = 12;

std::vector<SourcePosition> read_alias_sites(sqlite3_stmt *statement, int column) {
  const auto *cursor = static_cast<const char *>(sqlite3_column_blob(statement, column));
  if (cursor == nullptr) {
    return {};
  }
  const auto *end = cursor + sqlite3_column_bytes(statement, column);
  std::vector<SourcePosition> sites;
  while (cursor != end) {
    sites.push_back({detail::decode_varint(cursor), detail::decode_varint(cursor)});
  }
  return sites;
}

TraceRow read_trace_row(sqlite3_stmt *statement, int column) {
  return {sqlite3_column_int64(statement, column),
          sqlite3_column_int64(statement, column + 1),
          sqlite3_column_int64(statement, column + 2),
          sqlite3_column_int64(statement, column + 3),
          std::get<std::string>(read_value(statement, column + 4)),
          std::get<std::string>(read_value(statement, column + 5)),
          sqlite3_column_int64(statement, column + 6),
          sqlite3_column_int64(statement, column + 7),
          sqlite3_column_int64(statement, column + 8),
          sqlite3_column_int64(statement, column + 9),
          sqlite3_column_int64(statement, column + 10),
          read_alias_sites(statement, column + 11)};
}

void reset_statement(sqlite3_stmt *statement) {
  // sqlite3_step already reports execution failures. Reset even after a failed
  // or truncated statement and release the bound values before reusing it.
  sqlite3_reset(statement);
  sqlite3_clear_bindings(statement);
}

Statement prepare_query(sqlite3 *db, std::string_view sql) {
  const char *tail = nullptr;
  auto statement = prepare(db, sql, &tail);
  if (!statement || sqlite3_column_count(statement.get()) == 0) {
    throw QueryError("Enter a query statement. Use .help in the shell to list supported statements.");
  }
  const auto trailing_size = static_cast<std::size_t>(sql.data() + sql.size() - tail);
  if (trailing_size != 0 && prepare(db, std::string_view(tail, trailing_size))) {
    throw QueryError("You can only execute one statement at a time.");
  }
  if (sqlite3_stmt_readonly(statement.get()) == 0) {
    throw QueryError("Only read-only queries are allowed.");
  }
  return statement;
}

Result run_query(sqlite3 *db, std::string_view sql, const Bindings &parameters,
                 bool trace = false, StatementCache *cache = nullptr) {
  std::optional<ProgressBudget> progress;
  if (!trace) {
    progress.emplace(db);
  }
  Statement temporary(nullptr, sqlite3_finalize);
  std::unique_ptr<sqlite3_stmt, decltype(&reset_statement)> cached(nullptr, reset_statement);
  if (cache == nullptr) {
    temporary = prepare_query(db, sql);
  } else {
    auto entry = cache->find(sql);
    if (entry == cache->end()) {
      entry = cache->emplace(std::string(sql), prepare_query(db, sql)).first;
    }
    cached.reset(entry->second.get());
  }
  auto *statement = cache == nullptr ? temporary.get() : cached.get();
  bind_parameters(statement, parameters);

  const int column_count = sqlite3_column_count(statement) - (trace ? trace_columns : 0);
  Result result;
  result.columns.reserve(static_cast<std::size_t>(column_count));
  result.trace = trace;
  for (int column = 0; column < column_count; ++column) {
    const auto *name = sqlite3_column_name(statement, column);
    if (name == nullptr) {
      fail(db, SQLITE_NOMEM);
    }
    result.columns.emplace_back(name);
  }

  std::size_t bytes = 0;
  for (int code = sqlite3_step(statement); code != SQLITE_DONE;
       code = sqlite3_step(statement)) {
    if (code != SQLITE_ROW) {
      fail(db, code);
    }
    if (!trace) {
      if (result.rows.size() == max_rows) {
        result.truncated = true;
        break;
      }
      // Reject an oversized row before copying any of its values out of SQLite.
      for (int column = 0; column < column_count; ++column) {
        const auto size = value_size(statement, column);
        if (size > max_result_bytes - bytes) {
          result.truncated = true;
          break;
        }
        bytes += size;
      }
      if (result.truncated) {
        break;
      }
    }
    std::vector<Value> row;
    row.reserve(static_cast<std::size_t>(column_count));
    for (int column = 0; column < column_count; ++column) {
      row.push_back(read_value(statement, column));
    }
    result.rows.push_back(std::move(row));
    if (trace) {
      result.trace_rows.push_back(read_trace_row(statement, column_count));
    }
  }
  // Keep the original TRACE row shape when there are no conditional sites.
  if (trace) {
    constexpr std::size_t guard_columns = 4;
    const auto first_guard = result.columns.size() - guard_columns;
    const auto guarded = [first_guard](const auto &row) {
      return std::any_of(row.begin() + first_guard, row.end(), [](const Value &value) {
        const auto *text = std::get_if<std::string>(&value);
        return text && !text->empty();
      });
    };
    if (std::none_of(result.rows.begin(), result.rows.end(), guarded)) {
      result.columns.resize(first_guard);
      for (auto &row : result.rows) {
        row.resize(first_guard);
      }
    }
  }
  return result;
}
} // namespace

struct QueryEngine::NavigationCache {
  StatementCache statements;
  Statement trace_callers{nullptr, sqlite3_finalize};
};

struct QueryEngine::OverviewOffsets {
  struct Checkpoint {
    std::int64_t row, file_id;
  };
  struct Rows {
    std::int64_t count = 0;
    std::vector<Checkpoint> checkpoints;

    void add(std::int64_t file_id, std::int64_t rows) {
      // A file with no functions still contributes one row to the left join.
      // Keep a sparse index and let SQLite apply the remaining local offset.
      if (checkpoints.empty() || count - checkpoints.back().row >= 128) {
        checkpoints.push_back({count, file_id});
      }
      count += std::max(std::int64_t{1}, rows);
    }
  };

  bool file_ids_in_path_order = false;
  Rows all;
  std::map<std::string, Rows> languages;

  OverviewOffsets(const std::vector<SourceFile> &files,
                  const std::function<bool()> &cancelled) {
    const auto append = [&](std::size_t index) {
      detail::check_cancelled(cancelled);
      const auto &file = files[index];
      // The index loader inserts every file in input order into an empty table.
      const auto file_id = static_cast<std::int64_t>(index) + 1;
      const auto rows = static_cast<std::int64_t>(file.functions.size());
      all.add(file_id, rows);
      languages[file.language].add(file_id, rows);
    };
    // std::string order matches SQLite's BINARY collation on path.
    if (std::is_sorted(files.begin(), files.end(),
                       [](const auto &left, const auto &right) { return left.path < right.path; })) {
      file_ids_in_path_order = true;
      for (std::size_t index = 0; index < files.size(); ++index) {
        append(index);
      }
      return;
    }
    std::vector<std::size_t> order(files.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(),
              [&](auto left, auto right) { return files[left].path < files[right].path; });
    for (const auto index : order) {
      append(index);
    }
  }

  void seek(Bindings &bindings) const {
    const Rows *rows = &all;
    if (const auto language = bindings.find("language"); language != bindings.end()) {
      const auto entry = languages.find(std::get<std::string>(language->second));
      rows = entry == languages.end() ? nullptr : &entry->second;
    }
    auto &offset = std::get<std::int64_t>(bindings.at("offset"));
    if (rows == nullptr || offset >= rows->count) {
      bindings.at("limit") = std::int64_t{0};
      return;
    }
    const auto after = std::upper_bound(
        rows->checkpoints.begin(), rows->checkpoints.end(), offset,
        [](auto row, const auto &checkpoint) { return row < checkpoint.row; });
    const auto &start = *std::prev(after);
    bindings.at("start_file") = start.file_id;
    offset -= start.row;
  }
};

// Small indexes keep the original single-connection in-memory fast path.
// For large repositories all readers open the same private temporary file.
struct QueryEngine::Storage {
  std::string directory;
  std::string path;

  Storage() {
    const auto base = std::filesystem::absolute(std::filesystem::temp_directory_path());
    directory = (base / "sourcequery-XXXXXX").string();
    if (mkdtemp(directory.data()) == nullptr) {
      throw QueryError("Could not create a private temporary index directory.");
    }
    path = directory + "/index.sqlite";
  }
  ~Storage() {
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    std::filesystem::remove(directory, ignored);
  }
};

namespace {
bool use_disk(const std::vector<SourceFile> &files, const std::function<bool()> &cancelled) {
  if (files.size() >= 10'000) {
    return true;
  }
  std::size_t rows = 0;
  std::size_t text_bytes = 0;
  for (const auto &file : files) {
    detail::check_cancelled(cancelled);
    for (const auto &function : file.functions) {
      detail::check_cancelled(cancelled);
      rows += 1 + function.parameters.size() + function.calls.size() +
              function.parameter_uses.size();
      for (const auto &call : function.calls) {
        rows += call.arguments.size();
        for (const auto &argument : call.arguments) {
          text_bytes += argument.original_text_length != 0 ? argument.original_text_length
                                                           : argument.text.size();
        }
      }
      if (rows >= 100'000 || text_bytes >= 8 * 1024 * 1024) {
        return true;
      }
    }
  }
  return false;
}
} // namespace

void QueryEngine::protect() {
  execute(db_, "PRAGMA query_only = ON;");
  sqlite3_limit(db_, SQLITE_LIMIT_SQL_LENGTH, max_sql_bytes);
  sqlite3_limit(db_, SQLITE_LIMIT_LENGTH, max_value_bytes);
  check(db_, sqlite3_set_authorizer(db_, authorize, nullptr));
}

// Keep the exact parsed snapshot for lazy lifecycle construction, even if
// files on disk change before the first walk. All readers share one graph.
struct QueryEngine::Lifetime {
  std::once_flag ready;
  std::vector<SourceFile> files;
  std::unique_ptr<const LifecycleIndex> graph;
  // Lifecycle can discard syntax before the first GRAPH. Keep only its call
  // resolutions in that case. The desktop already has them in _call_targets.
  struct Target {
    std::uint32_t id;
    const char *status; // static resolver label
  };
  std::mutex construction;
  bool indexed_targets = false;
  std::vector<Target> targets;
  std::shared_ptr<const CodeGraph> code;

  std::shared_ptr<const CodeGraph> load_code(sqlite3 *db) {
    const std::lock_guard lock(construction);
    if (code) return code;
    auto result = std::make_shared<CodeGraph>();
    const auto scan = [&](const char *sql, auto receive) {
      auto statement = prepare(db, sql);
      int rc;
      while ((rc = sqlite3_step(statement.get())) == SQLITE_ROW) receive(statement.get());
      if (rc != SQLITE_DONE) fail(db, rc);
    };
    const auto text = [](sqlite3_stmt *row, int col) {
      return std::get<std::string>(read_value(row, col));
    };
    const auto id = [](sqlite3_stmt *row, int col) {
      const auto value = sqlite3_column_int64(row, col);
      if (value < 0 || value > std::numeric_limits<std::uint32_t>::max()) {
        throw QueryError("Code graph capacity exceeded.");
      }
      return static_cast<std::uint32_t>(value);
    };
    scan("SELECT id,path,language,has_errors FROM files ORDER BY id", [&](sqlite3_stmt *row) {
      if (id(row, 0) != result->files.size() + 1) throw QueryError("Unexpected file ID.");
      result->files.push_back({text(row, 1), text(row, 2), sqlite3_column_int(row, 3) != 0});
    });
    scan("SELECT id,file_id,name,line,column FROM functions ORDER BY id", [&](sqlite3_stmt *row) {
      if (id(row, 0) != result->functions.size() + 1) throw QueryError("Unexpected function ID.");
      ++result->files.at(id(row, 1) - 1).functions;
      result->functions.push_back({id(row, 1), text(row, 2), sqlite3_column_int(row, 3),
                                   sqlite3_column_int(row, 4)});
    });
    if (!indexed_targets && !graph) {
      // CLI-only graph materialization is lazy. Reuse the original resolver
      // even for zero-argument calls, which have no argument_links record.
      std::unordered_map<const Function *, std::uint32_t> ids;
      for (const auto &file : files) {
        for (const auto &fn : file.functions) ids.emplace(&fn, ids.size() + 1);
      }
      std::vector<Target> resolved;
      visit_links(files, {}, [&](const Call &, const CallResolution &r) {
        resolved.push_back({r.function ? ids.at(r.function) : 0, r.status});
      });
      targets.swap(resolved);
    }
    const char *calls = indexed_targets
        ? "SELECT c.function_id,c.callee,c.line,c.column,t.target_function_id,t.status "
          "FROM calls c JOIN _call_targets t ON c.id=t.call_id ORDER BY c.id"
        : "SELECT function_id,callee,line,column FROM calls ORDER BY id";
    scan(calls, [&](sqlite3_stmt *row) {
      const auto index = result->calls.size();
      const auto target = indexed_targets ? id(row, 4) : targets.at(index).id;
      auto status = indexed_targets ? text(row, 5) : std::string(targets.at(index).status);
      ++result->files.at(result->functions.at(id(row, 0) - 1).file - 1).calls;
      result->calls.push_back({id(row, 0), target, text(row, 1), std::move(status),
                               sqlite3_column_int(row, 2), sqlite3_column_int(row, 3)});
    });
    if (!indexed_targets && result->calls.size() != targets.size()) {
      throw QueryError("Incomplete graph target index.");
    }
    std::vector<Target>().swap(targets);
    code = std::move(result);
    return code;
  }

  Result run(const LifecycleQuery &request) {
    std::call_once(ready, [&] {
      const std::lock_guard lock(construction);
      std::vector<Target> resolved;
      LifecycleIndex::TargetVisitor save;
      if (!indexed_targets && !code) {
        save = [&](std::uint32_t id, const char *status) { resolved.push_back({id, status}); };
      }
      graph = std::make_unique<LifecycleIndex>(files, save);
      targets.swap(resolved);
      std::vector<SourceFile>().swap(files);
    });
    LifecycleResult walk;
    try {
      walk = graph->walk(request.source, request.destination, request.depth);
    } catch (const std::invalid_argument &error) {
      throw QueryError(error.what());
    }
    const std::string verdict = request.destination.path.empty() ? "open"
                                : walk.reached                  ? "reached"
                                : walk.limited                  ? "limited"
                                                                : "not observed";
    Result result;
    result.builtin = Builtin::lifecycle;
    result.columns = {"id", "parent", "via", "hop", "kind", "symbol", "path", "line",
                      "column", "function_name", "position", "branches", "status", "destination",
                      "detail"};
    // The walker appends a visit at first discovery. Preserve that predecessor
    // even when another edge later leads back to the source or to a join.
    struct Row {
      const LifecycleVisit *node;
      const LifecycleTransition *edge;
      std::size_t bytes;
      bool witness = false;
    };
    std::vector<Row> rows;
    std::vector<std::vector<const LifecycleTransition *>> parents(walk.visits.size());
    for (const auto &edge : walk.transitions) {
      parents.at(edge.to).push_back(&edge);
    }
    std::size_t total = 0;
    std::vector<std::size_t> first(walk.visits.size());
    const auto append = [&](const LifecycleVisit &node, const LifecycleTransition *edge) {
      const auto &point = node.point;
      const auto bytes = point.kind.size() + point.symbol.size() + point.path.size() +
                         point.function.size() + point.branches.size() + point.detail.size() +
                         node.status.size() + verdict.size() + (edge ? edge->kind.size() : 6) + 48;
      rows.push_back({&node, edge, bytes});
      total += bytes;
    };
    for (const auto &node : walk.visits) {
      first.at(node.id) = rows.size();
      if (node.id == 0) {
        append(node, nullptr);
      }
      for (const auto *edge : parents.at(node.id)) {
        append(node, edge);
      }
    }
    if (walk.reached && (rows.size() > max_rows || total > max_result_bytes)) {
      // Keep one complete shortest explanation when a wide branch would
      // otherwise hide the destination. Keep all IDs and other rows stable.
      const auto destination = std::find_if(walk.visits.begin(), walk.visits.end(),
                                            [](const auto &v) { return v.status == "destination"; });
      if (destination == walk.visits.end()) {
        throw QueryError("Lifecycle destination is missing from the walk.");
      }
      for (auto id = destination->id;;) {
        auto &row = rows.at(first.at(id));
        row.witness = true;
        if (id == 0) {
          break;
        }
        if (row.edge == nullptr || row.edge->from >= id) {
          throw QueryError("Incomplete lifecycle path.");
        }
        id = row.edge->from;
      }
      std::stable_partition(rows.begin(), rows.end(), [](const Row &r) { return r.witness; });
    }
    std::size_t remaining = max_result_bytes;
    for (const auto &row : rows) {
      if (result.rows.size() == max_rows || row.bytes > remaining) {
        if (row.witness) {
          throw QueryError("The lifecycle path exceeds the result size limit.");
        }
        result.truncated = true;
        return result;
      }
      remaining -= row.bytes;
      const auto &node = *row.node;
      const auto &point = node.point;
      result.rows.push_back({
          static_cast<std::int64_t>(node.id),
          row.edge ? Value{static_cast<std::int64_t>(row.edge->from)} : Value{},
          row.edge ? row.edge->kind : "source", static_cast<std::int64_t>(node.hop), point.kind,
          point.symbol, point.path, point.line, point.column, point.function, point.position,
          point.branches, node.status, verdict, point.detail});
    }
    result.truncated = walk.limited;
    return result;
  }
};

QueryEngine::QueryEngine(std::vector<SourceFile> files, const std::function<bool()> &cancelled,
                         CallGraphIndex call_graph)
    : lifetime_(std::make_shared<Lifetime>()) {
  detail::check_cancelled(cancelled);
  if (use_disk(files, cancelled)) {
    storage_ = std::make_shared<Storage>();
  }
  const char *name = storage_ ? storage_->path.c_str() : ":memory:";
  const int open_result =
      sqlite3_open_v2(name, &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
  try {
    check(db_, open_result);
    // A failed build always discards the private index. It is never reopened
    // after an interrupted build and no existing user data is modified.
    if (storage_) {
      execute(db_, "PRAGMA journal_mode = OFF; PRAGMA synchronous = OFF;"
                   "PRAGMA cache_size = -32768; PRAGMA temp_store = FILE;");
    }
    execute(db_, "PRAGMA foreign_keys = ON; BEGIN;");
    execute(db_, index_schema);
    // Direct argument flows stay distinct from consuming a call's result.
    execute(db_, R"sql(
CREATE TABLE _return_parameters (id INTEGER PRIMARY KEY);
CREATE TABLE _return_calls (id INTEGER PRIMARY KEY);
CREATE TABLE _forwarders (id INTEGER PRIMARY KEY);
CREATE TABLE _result_uses (
    producer INTEGER NOT NULL, consumer INTEGER NOT NULL, via TEXT NOT NULL, positions BLOB,
    preprocessor TEXT NOT NULL,
    UNIQUE(producer, consumer)
);
CREATE INDEX result_uses_by_consumer ON _result_uses(consumer);
)sql");
    // The flow edge rowid identifies a sparse entry only when it has aliases.
    execute(db_, "CREATE TABLE _trace_alias_sites (flow_id INTEGER PRIMARY KEY, "
                 "positions BLOB NOT NULL, preprocessor TEXT NOT NULL);");
    if (call_graph == CallGraphIndex::enabled) {
      execute(db_, call_graph_schema);
    }
    load_index(db_, files, cancelled, call_graph);
    overview_offsets_ = std::make_shared<OverviewOffsets>(files, cancelled);
    lifetime_->indexed_targets = call_graph == CallGraphIndex::enabled;
    lifetime_->files = std::move(files);
    create_indexes(db_, indexes, cancelled);
    if (call_graph == CallGraphIndex::enabled) {
      create_indexes(db_, call_graph_indexes, cancelled);
    }
    detail::check_cancelled(cancelled);
    execute(db_, "COMMIT;");
    protect();
    detail::check_cancelled(cancelled);
  } catch (...) {
    sqlite3_close(db_);
    throw;
  }
}

QueryEngine::QueryEngine(ReaderTag, const QueryEngine &source)
    : lifetime_(source.lifetime_), storage_(source.storage_),
      overview_offsets_(source.overview_offsets_) {
  const char *name = storage_ ? storage_->path.c_str() : ":memory:";
  const int flags = storage_ ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
  const int opened = sqlite3_open_v2(name, &db_, flags, nullptr);
  try {
    check(db_, opened);
    if (!storage_) {
      auto *copy = sqlite3_backup_init(db_, "main", source.db_, "main");
      if (copy == nullptr) {
        fail(db_, sqlite3_errcode(db_));
      }
      const int step = sqlite3_backup_step(copy, -1);
      check(db_, sqlite3_backup_finish(copy));
      if (step != SQLITE_DONE) {
        fail(db_, step);
      }
    }
    protect();
  } catch (...) {
    sqlite3_close(db_);
    throw;
  }
}

std::unique_ptr<QueryEngine> QueryEngine::reader() const {
  if (sqlite3_threadsafe() == 0) {
    throw QueryError("Concurrent queries require a thread-safe SQLite build.");
  }
  return std::unique_ptr<QueryEngine>(new QueryEngine(ReaderTag{}, *this));
}

QueryEngine::~QueryEngine() {
  navigation_cache_.reset();
  sqlite3_close(db_);
}

std::string QueryEngine::schema() { return index_schema; }

Result QueryEngine::navigate(std::string_view sql, const Bindings &parameters, bool trace) {
  // Only generated navigation templates enter this cache. Their SQL depends
  // on which clauses are present, and all argument values are bound separately.
  if (!navigation_cache_) {
    navigation_cache_ = std::make_unique<NavigationCache>();
  }
  // Builtins read indexed source text and TRACE breadcrumbs, both of which
  // can exceed the per-value limit on user-supplied SQL.
  const IndexedValueLimit indexed_values(db_);
  return run_query(db_, sql, parameters, trace, &navigation_cache_->statements);
}

Result QueryEngine::trace_parameter(std::int64_t id) {
  const auto query = compile_parameter_trace(id);
  auto result = navigate(query.sql, query.bindings, true);
  result.builtin = query.builtin;
  return result;
}

std::vector<TraceCallerSite> QueryEngine::trace_callers(std::int64_t origin_id) {
  if (origin_id <= 0) {
    return {};
  }
  if (!navigation_cache_) {
    navigation_cache_ = std::make_unique<NavigationCache>();
  }
  const IndexedValueLimit indexed_values(db_);
  auto &cached = navigation_cache_->trace_callers;
  if (!cached) {
    cached = prepare_query(db_, R"sql(
SELECT definition.name, file.path, argument.position,
       COALESCE(CAST(substr(CAST(argument.text AS BLOB), 1, ?2) AS TEXT), ''),
       argument.line, argument.column
FROM argument_links AS link INDEXED BY argument_links_by_target
CROSS JOIN arguments AS argument ON argument.id = link.argument_id
CROSS JOIN calls AS call ON call.id = argument.call_id
CROSS JOIN functions AS definition ON definition.id = call.function_id
CROSS JOIN files AS file ON file.id = definition.file_id
WHERE link.target_parameter_id = ?1 AND link.status = 'resolved'
ORDER BY file.path, call.line, call.column, argument.position, argument.id
)sql");
  }
  const std::unique_ptr<sqlite3_stmt, decltype(&reset_statement)> statement(cached.get(),
                                                                          reset_statement);
  bind_value(statement.get(), 1, origin_id);
  bind_value(statement.get(), 2, trace_caller_preview_bytes + 1);

  std::vector<TraceCallerSite> callers;
  for (int code = sqlite3_step(statement.get()); code != SQLITE_DONE;
       code = sqlite3_step(statement.get())) {
    if (code != SQLITE_ROW) {
      fail(db_, code);
    }
    auto preview = std::get<std::string>(read_value(statement.get(), 3));
    if (preview.size() > trace_caller_preview_bytes) {
      auto end = static_cast<std::size_t>(trace_caller_preview_bytes);
      while (end > 0 && (static_cast<unsigned char>(preview[end]) & 0xc0) == 0x80) {
        --end;
      }
      preview.resize(end);
      preview += "…";
    }
    callers.push_back({std::get<std::string>(read_value(statement.get(), 0)),
                       std::get<std::string>(read_value(statement.get(), 1)),
                       sqlite3_column_int64(statement.get(), 2), std::move(preview),
                       sqlite3_column_int64(statement.get(), 4),
                       sqlite3_column_int64(statement.get(), 5)});
  }
  return callers;
}

detail::CompletionMatches QueryEngine::completion_names(detail::CompletionName kind,
                                                        std::string_view prefix) const {
  using detail::CompletionName;
  std::string_view sql;
  switch (kind) {
  case CompletionName::function:
    sql = "SELECT name FROM functions WHERE name >= ?1 ORDER BY name LIMIT 1";
    break;
  case CompletionName::parameter:
    sql = "SELECT name FROM parameters WHERE name >= ?1 ORDER BY name LIMIT 1";
    break;
  case CompletionName::file:
    sql = "SELECT path FROM files WHERE path >= ?1 ORDER BY path LIMIT 1";
    break;
  case CompletionName::callee:
    sql = "SELECT callee FROM calls WHERE callee >= ?1 ORDER BY callee LIMIT 1";
    break;
  case CompletionName::language:
    sql = "SELECT language FROM language_totals WHERE language >= ?1 ORDER BY language LIMIT 1";
    break;
  }

  using Clock = std::chrono::steady_clock;
  const auto deadline = Clock::now() + std::chrono::milliseconds(10);
  auto statement = prepare(db_, sql);
  std::string lower(prefix);
  detail::CompletionMatches matches;
  for (int seek = 0; seek < 64 && Clock::now() < deadline; ++seek) {
    bind_value(statement.get(), 1, std::string_view(lower));
    const auto step = sqlite3_step(statement.get());
    if (step == SQLITE_DONE) {
      return matches;
    }
    if (step != SQLITE_ROW) {
      fail(db_, step);
    }
    const auto *data = reinterpret_cast<const char *>(sqlite3_column_text(statement.get(), 0));
    if (data == nullptr) {
      fail(db_, SQLITE_NOMEM);
    }
    const auto size = static_cast<std::size_t>(sqlite3_column_bytes(statement.get(), 0));
    const std::string_view name(data, size);
    if (name.substr(0, prefix.size()) != prefix) {
      return matches;
    }
    if (!name.empty() && name.size() <= 1024) {
      matches.names.emplace_back(name);
    }
    // Start the next indexed seek just past this name, skipping duplicates
    // without walking all of their rows. BINARY collation compares the full key.
    lower.assign(name);
    lower += '\0';
    check(db_, sqlite3_reset(statement.get()));
  }
  matches.incomplete = true;
  return matches;
}

std::shared_ptr<const CodeGraph> QueryEngine::code_graph() const {
  return lifetime_->load_code(db_);
}

Result QueryEngine::query(std::string_view sql, const Bindings &parameters) {
  if (auto lookup = reference(sql, parameters)) {
    return std::move(*lookup);
  }
  if (query_syntax::keyword(query_syntax::Lexer(sql).next(), "GRAPH")) {
    return query_graph(*this, sql, parameters);
  }
  if (auto walk = compile_lifecycle(sql, parameters)) {
    return lifetime_->run(*walk);
  }
  const auto run_navigation = [&](const TraceQuery &query) {
    const bool use_ordered = !query.probe_sql.empty() &&
                             !navigate(query.probe_sql, query.bindings).rows.empty();
    auto result = navigate(use_ordered ? query.ordered_sql : query.sql, query.bindings,
                           query.builtin == Builtin::trace);
    result.builtin = query.builtin;
    result.full_text = query.full_text;
    return result;
  };
  if (auto navigation =
          compile_navigation(sql, parameters, overview_offsets_->file_ids_in_path_order)) {
    if (navigation->seek_overview) {
      overview_offsets_->seek(navigation->bindings);
    }
    return run_navigation(*navigation);
  }
  if (auto trace = compile_trace(sql, parameters)) {
    return run_navigation(*trace);
  }
  if (auto locate = compile_locate(sql, parameters)) {
    return run_navigation(*locate);
  }
  if (sql.empty()) {
    throw QueryError("Enter a query statement. Use .help in the shell to list supported statements.");
  }
  return run_query(db_, sql, parameters);
}
} // namespace sq
