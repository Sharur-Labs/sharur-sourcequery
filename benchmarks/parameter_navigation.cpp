#include "parser.hpp"
#include "sql.hpp"

#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace {

using Row = std::vector<sq::Value>;
using Rows = std::vector<Row>;

constexpr auto origin = "catalog/current.py";
constexpr auto broad = "TRACE PARAMETER 'label' IN 'browse'";
constexpr auto scoped = "TRACE PARAMETER 'label' IN 'browse' FILE :path";
constexpr auto local = R"SQL(
SELECT path, function_name, parameter, via, callee, argument_position, argument, call_line
FROM flows
WHERE function_name = 'browse' AND parameter = 'label'
ORDER BY path, call_line, argument_position
)SQL";
const sq::Names edge_columns{
    "path", "function_name", "parameter", "via", "callee", "argument_position", "argument", "call_line",
};
constexpr auto find_parameter = R"SQL(
SELECT files.path, functions.name, parameters.name
FROM functions
JOIN files ON files.id = functions.file_id
LEFT JOIN parameters ON parameters.function_id = functions.id
    AND parameters.position = :position
WHERE functions.name = :callee AND files.language = 'python'
)SQL";
constexpr auto local_by_path = R"SQL(
SELECT path, function_name, parameter, via, callee, argument_position, argument, call_line
FROM flows
WHERE path = :path AND function_name = :function AND parameter = :parameter
ORDER BY call_line, argument_position
)SQL";

constexpr auto imports_format_label = R"PY(from labels import format_label

def browse(label):
    format_label(label)
)PY";

struct Fixture {
  std::string name;
  std::vector<std::pair<std::string, std::string_view>> files;
  Rows edges;
  Rows trace_steps;
  Rows other_origins;
};

const std::vector<Fixture> fixtures{
    {
        "three-file chain",
        {
            {origin, R"PY(from labels import format_label

def browse(label):
    title = label
    format_label("draft", title)
)PY"},
            {"labels.py", R"PY(from preview import render_preview

def format_label(style, text):
    caption = text
    render_preview(caption)
)PY"},
            {"preview.py", R"PY(def render_preview(caption):
    display(caption)
)PY"},
        },
        {
            {origin, "browse", "label", "title", "format_label", 2, "title", 5},
            {"labels.py", "format_label", "text", "caption", "render_preview", 1, "caption", 5},
            {"preview.py", "render_preview", "caption", "", "display", 1, "caption", 2},
        },
        {
            {origin, 1, "resolved", "labels.py"},
            {"labels.py", 2, "resolved", "preview.py"},
            {"preview.py", 3, "unresolved", std::monostate{}},
        },
        {},
    },
    {
        "duplicate origin",
        {
            {"catalog/archive.py", R"PY(def browse(label):
    write_archive(label)
)PY"},
            {origin, imports_format_label},
            {"labels.py", R"PY(def format_label(text):
    display(text)
)PY"},
        },
        {
            {origin, "browse", "label", "", "format_label", 1, "label", 4},
            {"labels.py", "format_label", "text", "", "display", 1, "text", 2},
        },
        {
            {origin, 1, "resolved", "labels.py"},
            {"labels.py", 2, "unresolved", std::monostate{}},
        },
        {{"catalog/archive.py", "browse", "label", "", "write_archive", 1, "label", 2}},
    },
    {
        "ambiguous callee",
        {
            {origin, imports_format_label},
            {"labels.py", R"PY(def format_label(text):
    display(text)
)PY"},
            {"src/labels.py", R"PY(def format_label(text):
    write_archive(text)
)PY"},
        },
        {{origin, "browse", "label", "", "format_label", 1, "label", 4}},
        {{origin, 1, "ambiguous", std::monostate{}}},
        {},
    },
    {
        "missing callee",
        {{origin, imports_format_label}},
        {{origin, "browse", "label", "", "format_label", 1, "label", 4}},
        {{origin, 1, "unresolved", std::monostate{}}},
        {},
    },
};

Rows project(const sq::Result &result, const sq::Names &columns) {
  std::vector<std::size_t> indices;
  for (const auto &name : columns) {
    const auto column = std::find(result.columns.begin(), result.columns.end(), name);
    if (column == result.columns.end()) {
      throw std::runtime_error("Missing result column " + name);
    }
    indices.push_back(static_cast<std::size_t>(column - result.columns.begin()));
  }
  Rows projected;
  for (const auto &row : result.rows) {
    Row values;
    for (const auto index : indices) {
      values.push_back(row.at(index));
    }
    projected.push_back(std::move(values));
  }
  return projected;
}

struct Run {
  sq::QueryEngine &engine;
  std::size_t commands = 0;
  std::size_t rows = 0;

  sq::Result query(std::string_view statement, const sq::Bindings &bindings = {}) {
    auto result = engine.query(statement, bindings);
    if (result.truncated) {
      throw std::runtime_error("Benchmark query was truncated");
    }
    ++commands;
    rows += result.rows.size();
    return result;
  }
};

Rows manual(Run &run) {
  constexpr std::size_t path_column = 0;
  constexpr std::size_t callee_column = 4;
  constexpr std::size_t position_column = 5;
  auto pending = run.query(local).rows;
  pending.erase(std::remove_if(pending.begin(), pending.end(), [](const Row &edge) {
    return edge[path_column] != sq::Value{origin};
  }), pending.end());

  std::set<Row> seen{{origin, "browse", "label"}};
  for (std::size_t index = 0; index < pending.size(); ++index) {
    const auto &edge = pending[index];
    const auto candidates = run.query(find_parameter, {
        {"callee", edge[callee_column]}, {"position", edge[position_column]},
    });
    if (candidates.rows.size() != 1) {
      continue;
    }
    const auto &identity = candidates.rows.front();
    if (std::holds_alternative<std::monostate>(identity[2]) || !seen.insert(identity).second) {
      continue;
    }
    const auto next = run.query(local_by_path, {
        {"path", identity[0]}, {"function", identity[1]}, {"parameter", identity[2]},
    });
    pending.insert(pending.end(), next.rows.begin(), next.rows.end());
  }
  return pending;
}

std::size_t difference(const Rows &expected, const Rows &actual) {
  return std::count_if(expected.begin(), expected.end(), [&](const Row &row) {
    return std::find(actual.begin(), actual.end(), row) == actual.end();
  });
}

void measure(const Fixture &fixture) {
  std::vector<sq::SourceFile> files;
  for (const auto &[path, source] : fixture.files) {
    auto file = sq::parse_file(path, source, sq::language_for(path));
    if (file.has_errors) {
      throw std::runtime_error("Fixture parse failed for " + fixture.name + " in " + path);
    }
    files.push_back(std::move(file));
  }
  sq::QueryEngine engine(files);
  const sq::Bindings path{{"path", origin}};
  const auto sample = [&](const char *label, const Rows &expected, auto workflow) {
    Run run{engine};
    const auto actual = workflow(run);
    std::cout << std::left << std::setw(19) << fixture.name << std::setw(18) << label
              << std::right << std::setw(8) << run.commands << std::setw(6) << run.rows
              << std::setw(8) << difference(fixture.edges, actual)
              << std::setw(6) << difference(actual, fixture.edges) << '\n';
    if (!std::is_permutation(actual.begin(), actual.end(), expected.begin(), expected.end())) {
      throw std::runtime_error(fixture.name + " / " + label + " returned different forwarding rows");
    }
  };

  Rows immediate;
  std::copy_if(fixture.edges.begin(), fixture.edges.end(), std::back_inserter(immediate),
               [](const Row &edge) { return edge.front() == sq::Value{origin}; });
  auto local_rows = immediate;
  local_rows.insert(local_rows.end(), fixture.other_origins.begin(), fixture.other_origins.end());
  auto broad_rows = fixture.edges;
  broad_rows.insert(broad_rows.end(), fixture.other_origins.begin(), fixture.other_origins.end());
  sample("local flows", local_rows, [](Run &run) {
    return run.query(local).rows;
  });
  sample("A: manual", fixture.edges, manual);
  sample("B: broad TRACE", broad_rows, [](Run &run) {
    return project(run.query(broad), edge_columns);
  });
  sample("B: exact origin", fixture.edges, [&](Run &run) {
    const auto result = run.query(scoped, path);
    if (project(result, {"origin_path"}) != Rows(fixture.trace_steps.size(), Row{origin}) ||
        project(result, {"path", "hop", "status", "target_path"}) != fixture.trace_steps) {
      throw std::runtime_error(fixture.name + " returned different trace origins, hops or statuses");
    }
    return project(result, edge_columns);
  });
  sample("local flows path", immediate, [&](Run &run) {
    return run.query(local_by_path, {{"path", origin}, {"function", "browse"},
                                     {"parameter", "label"}}).rows;
  });
}

} // namespace

int main() {
  try {
    std::cout << std::left << std::setw(19) << "Fixture" << std::setw(18) << "Workflow"
              << std::right << std::setw(8) << "Commands" << std::setw(6) << "Rows"
              << std::setw(8) << "Missing" << std::setw(6) << "Extra" << '\n';
    for (const auto &fixture : fixtures) {
      measure(fixture);
    }
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "Parameter navigation benchmark: " << error.what() << '\n';
    return 1;
  }
}
