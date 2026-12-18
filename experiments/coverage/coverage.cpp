#include "cli.hpp"
#include "sql.hpp"

#include <algorithm>
#include <charconv>
#include <iostream>
#include <sstream>

namespace {
using Number = std::int64_t;
constexpr Number max_page_size = 1000;

constexpr std::string_view page_sql = R"sql(
SELECT source.path, call.line, call.column, caller.name, call.callee, call.id
FROM calls AS call
JOIN functions AS caller ON caller.id = call.function_id
JOIN files AS source ON source.id = caller.file_id
WHERE call.callee = :callee
  AND (:continued = 0 OR (source.path, call.line, call.column, call.id) >
                         (:last_path, :last_line, :last_column, :last_id))
ORDER BY source.path, call.line, call.column, call.id
LIMIT :page_size;
)sql";

Number page_size(std::string_view text) {
  Number value = 0;
  const auto *end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || value < 1 || value > max_page_size) {
    throw std::invalid_argument("PAGE_SIZE must be an integer from 1 to 1000");
  }
  return value;
}

std::string display(std::string_view text) {
  return sq::detail::display_text(text, std::string_view::npos);
}

void report(const std::filesystem::path &root, const std::string &callee, Number limit) {
  std::ostringstream warnings;
  const auto files = sq::discover(root, warnings);
  sq::QueryEngine index(files);
  const auto count =
      index.query("SELECT count(*) FROM calls WHERE callee = :callee;", {{"callee", callee}});
  const auto total = std::get<Number>(count.rows.at(0).at(0));
  std::map<std::string, Number> partial;
  for (const auto &file : files) {
    if (file.has_errors) {
      partial.emplace(file.path, 0);
    }
  }

  const auto skips = warnings.str();
  std::cerr << "Indexed files: " << files.size() << "\nIndexed matches: " << total
            << "\nDiscovery skip warnings: " << std::count(skips.begin(), skips.end(), '\n') << '\n'
            << skips;
  std::cout << "Path\tLine\tColumn\tFunction\tCallee\tCall ID\n";

  sq::Bindings cursor{{"callee", callee},       {"page_size", limit},
                      {"continued", Number{0}}, {"last_path", std::string{}},
                      {"last_line", Number{0}}, {"last_column", Number{0}},
                      {"last_id", Number{0}}};
  Number returned = 0;
  for (Number page = 1; returned < total; ++page) {
    const auto result = index.query(page_sql, cursor);
    if (result.rows.empty()) {
      throw sq::QueryError("Could not continue after " + std::to_string(returned) + " of " +
                           std::to_string(total) + " indexed matches.");
    }
    for (const auto &row : result.rows) {
      const auto &path = std::get<std::string>(row.at(0));
      std::cout << display(path) << '\t' << std::get<Number>(row.at(1)) << '\t'
                << std::get<Number>(row.at(2)) << '\t' << display(std::get<std::string>(row.at(3)))
                << '\t' << display(std::get<std::string>(row.at(4))) << '\t'
                << std::get<Number>(row.at(5)) << '\n';
      if (const auto found = partial.find(path); found != partial.end()) {
        ++found->second;
      }
    }
    const auto &last = result.rows.back();
    cursor.at("last_path") = last.at(0);
    cursor.at("last_line") = last.at(1);
    cursor.at("last_column") = last.at(2);
    cursor.at("last_id") = last.at(5);
    cursor.at("continued") = Number{1};
    returned += static_cast<Number>(result.rows.size());
    std::cerr << "Page " << page << ": " << result.rows.size() << " returned, " << total - returned
              << " remaining\n";
  }

  std::cerr << "Returned: " << returned << " of " << total << " indexed matches\n"
            << "Partial parse paths: " << partial.size() << '\n';
  for (const auto &[path, matches] : partial) {
    std::cerr << "  " << display(path) << ": " << matches
              << (matches == 1 ? " indexed match\n" : " indexed matches\n");
  }
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 3 || argc > 4) {
    std::cerr << "Usage: coverage DIRECTORY CALLEE [PAGE_SIZE]\n";
    return 2;
  }
  try {
    const std::string callee = argv[2];
    if (callee.empty() || !sq::detail::valid_utf8(callee)) {
      throw std::invalid_argument("CALLEE must be nonempty UTF-8 text");
    }
    report(argv[1], callee, argc == 4 ? page_size(argv[3]) : max_page_size);
    return 0;
  } catch (const std::exception &error) {
    sq::detail::diagnostic(std::cerr, "error", error.what());
    return 1;
  }
}
