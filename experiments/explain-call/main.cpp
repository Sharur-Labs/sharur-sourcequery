#include "resolver_bridge.hpp"

#include "cli.hpp"
#include "sql.hpp"

#include <charconv>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

struct Location {
  std::string path;
  int line;
  int column;
};

int positive_integer(std::string_view text) {
  int value = 0;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || value <= 0) {
    throw std::invalid_argument("line and UTF-8 byte column must be positive integers");
  }
  return value;
}

Location parse_location(std::string_view text) {
  const auto last = text.rfind(':');
  const auto before_column = text.substr(0, last);
  const auto previous = before_column.rfind(':');
  if (last == std::string_view::npos || previous == std::string_view::npos || previous == 0) {
    throw std::invalid_argument("expected an exact repository-relative path:line:byte-column");
  }
  return {std::string(text.substr(0, previous)),
          positive_integer(text.substr(previous + 1, last - previous - 1)),
          positive_integer(text.substr(last + 1))};
}

sq::experimental::CallSite select_call(const std::vector<sq::SourceFile> &files,
                                       const Location &where) {
  std::optional<sq::experimental::CallSite> selected;
  for (const auto &file : files) {
    if (file.path != where.path) {
      continue;
    }
    if (file.language != "javascript") {
      throw std::invalid_argument("this experiment explains JavaScript calls only");
    }
    for (const auto &function : file.functions) {
      for (const auto &call : function.calls) {
        if (call.line == where.line && call.column == where.column) {
          if (selected.has_value()) {
            throw std::invalid_argument("multiple indexed calls share these exact coordinates");
          }
          selected.emplace(sq::experimental::CallSite{file, function, call});
        }
      }
    }
  }
  if (!selected.has_value()) {
    throw std::invalid_argument("no indexed call starts at these exact coordinates");
  }
  return *selected;
}

std::string visible(std::string_view value) {
  return sq::detail::display_text(value, std::numeric_limits<std::size_t>::max());
}

void print_partial_parse(std::string_view role, std::string_view path, bool has_errors) {
  if (has_errors) {
    std::cout << "parse evidence: " << role << ' ' << visible(path)
              << " contains syntax errors; evidence uses the recovered parse\n";
  }
}

void print_explanation(const Location &where, sq::experimental::CallSite site,
                       const sq::experimental::Explanation &result) {
  std::cout << "call: " << visible(where.path) << ':' << where.line << ':' << where.column << '\n'
            << "spelling: " << visible(site.call.callee) << '\n'
            << "caller: " << visible(site.caller.name) << '\n'
            << "resolver status: " << result.status << '\n'
            << "decision stage: " << result.stage << '\n'
            << "evidence: " << result.reason << '\n';
  print_partial_parse("caller", site.file.path, site.file.has_errors);
  for (const auto *binding : result.file_imports) {
    std::cout << "file import: " << visible(binding->local) << " <- "
              << (binding->member.empty() ? "*" : visible(binding->member)) << " from "
              << visible(binding->module) << '\n';
  }
  if (result.shadowing_parameter != nullptr) {
    const auto &parameter = *result.shadowing_parameter;
    std::cout << "shadowing parameter: " << visible(parameter.name) << " at " << visible(where.path)
              << ':' << parameter.line << ':' << parameter.column << '\n';
  }
  if (!result.examined_module.empty()) {
    std::cout << "indexed module path checked: " << visible(result.examined_module) << '\n';
    print_partial_parse("examined module", result.examined_module,
                        result.examined_module_has_errors);
  }
  if (result.target != nullptr && result.target_file != nullptr) {
    const auto &target = *result.target;
    std::cout << "target: " << visible(target.name) << " at " << visible(result.target_file->path)
              << ':' << target.line << ':' << target.column << '\n';
    print_partial_parse("target", result.target_file->path, result.target_file->has_errors);
  } else {
    std::cout << "target: no unique indexed function\n";
  }
}

void print_argument_links(sq::QueryEngine &engine, const Location &where,
                          std::size_t argument_count) {
  const auto links = engine.query(R"sql(
    SELECT a.position, al.status, p.name, target_file.path, p.line, p.column
    FROM files f
    JOIN functions caller ON caller.file_id = f.id
    JOIN calls c ON c.function_id = caller.id
    JOIN arguments a ON a.call_id = c.id
    LEFT JOIN argument_links al ON al.argument_id = a.id
    LEFT JOIN parameters p ON p.id = al.target_parameter_id
    LEFT JOIN functions target ON target.id = p.function_id
    LEFT JOIN files target_file ON target_file.id = target.file_id
    WHERE f.path = :path AND c.line = :line AND c.column = :column
    ORDER BY a.position
  )sql",
                                  {{"path", where.path},
                                   {"line", std::int64_t{where.line}},
                                   {"column", std::int64_t{where.column}}});
  if (links.rows.empty()) {
    std::cout << "argument_links: no rows"
              << (argument_count == 0 ? " (call has no arguments)" : " (no matching argument rows)")
              << '\n';
    return;
  }
  for (const auto &row : links.rows) {
    std::cout << "argument_links[" << std::get<std::int64_t>(row[0]) << "]: ";
    const auto *status = std::get_if<std::string>(&row[1]);
    std::cout << (status == nullptr ? "no link row" : visible(*status));
    if (const auto *parameter = std::get_if<std::string>(&row[2])) {
      std::cout << " -> " << visible(*parameter) << " at " << visible(std::get<std::string>(row[3]))
                << ':' << std::get<std::int64_t>(row[4]) << ':' << std::get<std::int64_t>(row[5]);
    }
    std::cout << '\n';
  }
  if (links.truncated) {
    std::cout << "argument_links: remaining rows omitted by the query result limit\n";
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 3) {
    std::cerr << "Usage: explain-call <index-root> <relative-path:line:byte-column>\n";
    return 2;
  }
  try {
    const auto where = parse_location(argv[2]);
    const auto files = sq::discover(argv[1], std::cerr);
    const auto site = select_call(files, where);
    const auto result = sq::experimental::explain(files, site);
    sq::QueryEngine engine(files);
    print_explanation(where, site, result);
    print_argument_links(engine, where, site.call.arguments.size());
    return 0;
  } catch (const std::exception &error) {
    sq::detail::diagnostic(std::cerr, "error", error.what());
    return 1;
  }
}
