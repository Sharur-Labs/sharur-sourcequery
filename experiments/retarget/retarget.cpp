#include "cli.hpp"
#include "sql.hpp"

#include <algorithm>
#include <iostream>
#include <set>
#include <sstream>
#include <tuple>

namespace {
using Number = std::int64_t;
using Row = std::vector<sq::Value>;
using Definition = std::tuple<std::string, Number, Number, std::string>;

// The coordinates belong to the caller. SQLite row IDs are local to one snapshot.
using Site = std::tuple<std::string, Number, Number, Number, Number>;

struct Call {
  Number id;
  std::string caller;
  std::string callee;
  std::vector<std::pair<Number, std::string>> arguments;
  std::set<Definition> targets;
  std::set<std::string> failures;
};

const Definition *unique_target(const Call &call) {
  return call.failures.empty() && call.targets.size() == 1 ? &*call.targets.begin() : nullptr;
}

using Snapshot = std::map<Site, std::vector<Call>>;

enum class Column : std::uint8_t {
  id,
  path,
  call_line,
  call_column,
  function_line,
  function_column,
  caller,
  callee,
  argument_position,
  argument_text,
  status,
  target_path,
  target_line,
  target_column,
  target_name
};

const sq::Value &column(const Row &row, Column field) {
  return row.at(static_cast<std::size_t>(field));
}

template <typename T> const T &value(const Row &row, Column field) {
  return std::get<T>(column(row, field));
}

Snapshot load(const std::filesystem::path &path) {
  std::ostringstream diagnostics;
  const auto files = sq::discover(path, diagnostics);
  if (!diagnostics.str().empty() ||
      std::any_of(files.begin(), files.end(), [](const auto &file) { return file.has_errors; })) {
    throw std::runtime_error("Snapshot could not be indexed completely: " + path.string() + " " +
                             diagnostics.str());
  }
  sq::QueryEngine index(files);
  const auto evidence = index.query(R"sql(
SELECT call.id, source.path, call.line, call.column, caller.line, caller.column,
       caller.name, call.callee, argument.position, argument.text, link.status,
       destination.path, target.line, target.column, target.name
FROM calls AS call
JOIN functions AS caller ON caller.id = call.function_id
JOIN files AS source ON source.id = caller.file_id
LEFT JOIN arguments AS argument ON argument.call_id = call.id
LEFT JOIN argument_links AS link ON link.argument_id = argument.id
LEFT JOIN parameters AS parameter ON parameter.id = link.target_parameter_id
LEFT JOIN functions AS target ON target.id = parameter.function_id
LEFT JOIN files AS destination ON destination.id = target.file_id
WHERE source.language = 'javascript'
ORDER BY call.id, argument.position;
)sql");
  if (evidence.truncated) {
    throw std::runtime_error("The query result was truncated for snapshot: " + path.string());
  }

  Snapshot snapshot;
  for (const auto &row : evidence.rows) {
    const Site site{value<std::string>(row, Column::path), value<Number>(row, Column::call_line),
                    value<Number>(row, Column::call_column),
                    value<Number>(row, Column::function_line),
                    value<Number>(row, Column::function_column)};
    auto &calls = snapshot[site];
    const auto id = value<Number>(row, Column::id);
    if (calls.empty() || calls.back().id != id) {
      calls.push_back({id,
                       value<std::string>(row, Column::caller),
                       value<std::string>(row, Column::callee),
                       {},
                       {},
                       {}});
    }
    auto &call = calls.back();
    if (std::holds_alternative<std::monostate>(column(row, Column::argument_position))) {
      continue;
    }
    call.arguments.emplace_back(value<Number>(row, Column::argument_position),
                                value<std::string>(row, Column::argument_text));
    const auto *status = std::get_if<std::string>(&column(row, Column::status));
    if (status == nullptr) {
      call.failures.emplace("missing link");
    } else if (*status == "resolved") {
      if (std::holds_alternative<std::monostate>(column(row, Column::target_path))) {
        call.failures.emplace("incomplete target");
      } else {
        call.targets.emplace(value<std::string>(row, Column::target_path),
                             value<Number>(row, Column::target_line),
                             value<Number>(row, Column::target_column),
                             value<std::string>(row, Column::target_name));
      }
    } else if (*status != "unmapped") {
      call.failures.insert(*status);
    }
  }
  return snapshot;
}

std::string coordinates(const std::string &path, Number line, Number column_number) {
  return path + ':' + std::to_string(line) + ':' + std::to_string(column_number);
}

std::string describe(const Call &call) {
  if (const auto *target = unique_target(call)) {
    const auto &[path, line, column_number, name] = *target;
    return coordinates(path, line, column_number) + " (" + name + ')';
  }
  if (call.arguments.empty()) {
    return "zero arguments";
  }
  if (call.targets.size() > 1 || call.failures.count("ambiguous") != 0) {
    return "ambiguous";
  }
  if (call.failures.size() == 1) {
    return *call.failures.begin();
  }
  return call.failures.empty() ? "unmapped" : "mixed link evidence";
}

void print_row(std::string_view decision, const Site &site, std::string_view callee,
               std::string_view before, std::string_view after) {
  const auto location = coordinates(std::get<0>(site), std::get<1>(site), std::get<2>(site));
  const auto cell = [](std::string_view text) {
    return sq::detail::display_text(text, std::string_view::npos);
  };
  std::cout << decision << '\t' << cell(location) << '\t' << cell(callee) << '\t' << cell(before)
            << '\t' << cell(after) << '\n';
}

void compare(const Snapshot &before, const Snapshot &after) {
  std::cout << "Decision\tCall site\tCallee\tBefore\tAfter\n";
  if (before.empty() || after.empty()) {
    if (before.empty()) {
      sq::detail::diagnostic(std::cerr, "warning",
                             "The before snapshot has no indexed JavaScript call sites.");
    }
    if (after.empty()) {
      sq::detail::diagnostic(std::cerr, "warning",
                             "The after snapshot has no indexed JavaScript call sites.");
    }
    return;
  }

  bool shared = false;
  for (const auto &[site, earlier] : before) {
    const auto current = after.find(site);
    if (current == after.end()) {
      continue;
    }
    shared = true;
    if (earlier.size() != 1 || current->second.size() != 1) {
      print_row("Ambiguous call site", site, "", "", "");
      continue;
    }
    const auto &left = earlier.front();
    const auto &right = current->second.front();
    std::string_view decision = "Inconclusive";
    if (std::tie(left.caller, left.callee, left.arguments) !=
        std::tie(right.caller, right.callee, right.arguments)) {
      decision = "Call edited";
    } else if (const auto *previous = unique_target(left)) {
      if (const auto *next = unique_target(right)) {
        decision = *previous == *next ? "Same target" : "Retargeted";
      }
    }
    print_row(decision, site, left.callee, describe(left), describe(right));
  }
  if (!shared) {
    sq::detail::diagnostic(
        std::cerr, "warning",
        "No shared JavaScript call site coordinates. Comparison requires the "
        "same relative path, enclosing function start, and call line and byte column.");
  }
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    std::cerr << "Usage: retarget BEFORE_DIRECTORY AFTER_DIRECTORY\n"
                 "Compare indexed JavaScript call sites in two snapshots.\n";
    return 2;
  }
  try {
    const auto before = load(argv[1]);
    const auto after = load(argv[2]);
    compare(before, after);
    return 0;
  } catch (const std::exception &error) {
    sq::detail::diagnostic(std::cerr, "error", error.what());
    return 1;
  }
}
