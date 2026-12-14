#include "pack.hpp"
#include "cli.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <future>
#include <set>
#include <utility>

namespace sq {
namespace {
constexpr std::size_t max_pack_bytes = std::size_t{1024} * 1024;
constexpr std::string_view whitespace = " \t\n\r\f\v";

[[noreturn]] void pack_error(std::string_view source, std::size_t line, std::string_view message) {
  throw std::invalid_argument(std::string(source) + ':' + std::to_string(line) + ": " +
                              std::string(message));
}

std::string_view trim(std::string_view text) {
  const auto start = text.find_first_not_of(whitespace);
  if (start == std::string_view::npos) {
    return {};
  }
  return text.substr(start, text.find_last_not_of(whitespace) - start + 1);
}

bool id_character(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
         ch == '_' || ch == '.' || ch == '-';
}

bool valid_id(std::string_view value) {
  return !value.empty() && value.size() <= 64 &&
         std::all_of(value.begin(), value.end(), id_character);
}

void read_id(std::string_view comment, std::string &id, std::string_view source, std::size_t line) {
  const auto text = trim(comment);
  if (text.substr(0, 3) != "id:") {
    return;
  }
  const auto requested = trim(text.substr(3));
  if (!valid_id(requested)) {
    pack_error(source, line,
               "query ID must contain 1–64 letters, digits, dots, underscores or hyphens");
  }
  if (!id.empty()) {
    pack_error(source, line, "more than one ID before a statement");
  }
  id = requested;
}

void read_expect_rows(std::string_view comment, std::optional<std::int64_t> &expected_rows,
                      std::string_view source, std::size_t line) {
  constexpr std::string_view token = "expect-rows";
  const auto text = trim(comment);
  if (text.substr(0, token.size()) != token) {
    return;
  }
  const auto suffix = text.substr(token.size());
  if (!suffix.empty() && id_character(suffix.front())) {
    return;
  }
  if (suffix.empty() || suffix.front() != ':') {
    pack_error(source, line, "expected ':' immediately after expect-rows");
  }
  if (expected_rows.has_value()) {
    pack_error(source, line, "more than one row expectation before a statement");
  }
  const auto requested = trim(suffix.substr(1));
  if (!requested.empty() && requested.front() >= '0' && requested.front() <= '9') {
    std::int64_t count = 0;
    const auto *end = requested.data() + requested.size();
    const auto parsed = std::from_chars(requested.data(), end, count);
    if (parsed.ec == std::errc{} && parsed.ptr == end) {
      expected_rows = count;
      return;
    }
  }
  pack_error(source, line, "expect-rows must be a nonnegative 64-bit decimal integer");
}

std::size_t quoted_end(std::string_view contents, std::size_t start) {
  const char opener = contents[start];
  const char closer = opener == '[' ? ']' : opener;
  std::size_t end = start + 1;
  while ((end = contents.find(closer, end)) != std::string_view::npos) {
    ++end;
    if (opener == '[' || end == contents.size() || contents[end] != closer) {
      return end;
    }
    ++end;
  }
  return std::string_view::npos;
}

void append_statement(std::vector<PackQuery> &queries, std::string sql, std::string_view source,
                      std::size_t line, std::string &id,
                      std::optional<std::int64_t> &expected_rows) {
  if (queries.size() >= max_pack_queries) {
    pack_error(source, line, "query pack exceeds 256 statements");
  }
  queries.push_back({std::move(sql), std::string(source), line, std::exchange(id, {}),
                     std::exchange(expected_rows, std::nullopt)});
}

PackOutcome execute(QueryEngine &engine, const Bindings &bindings, const PackQuery &query) {
  try {
    if (!detail::valid_utf8(query.sql) || query.sql.find('\0') != std::string::npos) {
      throw QueryError("query must be valid UTF-8 without NUL bytes");
    }
    return engine.query(query.sql, bindings);
  } catch (const std::exception &error) {
    return std::string(error.what());
  }
}
} // namespace

std::string pack_query_id(const PackQuery &query, std::size_t index) {
  return query.id.empty() ? "query-" + std::to_string(index + 1) : query.id;
}

PackStatus pack_status(const PackOutcome &outcome) {
  if (const auto *result = std::get_if<Result>(&outcome)) {
    return result->truncated ? PackStatus::truncated : PackStatus::ok;
  }
  return PackStatus::error;
}

std::string_view pack_status_name(PackStatus status) {
  switch (status) {
  case PackStatus::ok:
    return "ok";
  case PackStatus::truncated:
    return "truncated";
  case PackStatus::error:
    return "error";
  }
  return "error";
}

PackCoverage pack_coverage(const std::vector<SourceFile> &files, std::size_t discovery_warnings) {
  const auto partial = std::count_if(files.begin(), files.end(),
                                     [](const SourceFile &file) { return file.has_errors; });
  return {files.size(), static_cast<std::size_t>(partial), discovery_warnings};
}

bool pack_coverage_complete(const PackCoverage &coverage) {
  return coverage.indexed_files != 0 && coverage.parse_error_files == 0 &&
         coverage.discovery_warnings == 0;
}

void require_pack_expectations(const std::vector<PackQuery> &queries) {
  if (std::none_of(queries.begin(), queries.end(),
                   [](const PackQuery &query) { return query.expected_rows.has_value(); })) {
    throw std::invalid_argument("Checking row expectations requires at least one -- expect-rows: N "
                                "comment before a statement");
  }
}

std::optional<PackExpectation> pack_expectation(const PackQuery &query, const PackOutcome &outcome,
                                                const PackCoverage &coverage) {
  if (!query.expected_rows.has_value()) {
    return std::nullopt;
  }
  const auto expected = *query.expected_rows;
  const auto *result = std::get_if<Result>(&outcome);
  if (result == nullptr) {
    return PackExpectation{PackExpectationStatus::incomplete, expected, std::nullopt,
                           "query error"};
  }
  const auto returned = static_cast<std::int64_t>(result->rows.size());
  if (result->truncated) {
    return PackExpectation{PackExpectationStatus::incomplete, expected, returned,
                           "truncated result"};
  }
  if (!pack_coverage_complete(coverage)) {
    return PackExpectation{PackExpectationStatus::incomplete, expected, returned,
                           "incomplete index"};
  }
  const auto status =
      returned == expected ? PackExpectationStatus::passed : PackExpectationStatus::failed;
  return PackExpectation{status, expected, returned, {}};
}

std::string_view pack_expectation_status_name(PackExpectationStatus status) {
  switch (status) {
  case PackExpectationStatus::passed:
    return "passed";
  case PackExpectationStatus::failed:
    return "failed";
  case PackExpectationStatus::incomplete:
    return "incomplete";
  }
  return "incomplete";
}

std::string pack_expectation_message(const PackExpectation &expectation) {
  auto message = "Row expectation " +
                 std::string(pack_expectation_status_name(expectation.status)) + " (expected " +
                 std::to_string(expectation.expected_rows);
  message += expectation.actual_rows.has_value()
                 ? ", returned " + std::to_string(*expectation.actual_rows)
                 : ", row count unavailable";
  if (!expectation.reason.empty()) {
    message += ", ";
    message += expectation.reason;
  }
  return message + ')';
}

std::vector<PackQuery> parse_query_pack(std::string_view contents, std::string_view source,
                                        bool check_expectations) {
  if (contents.size() > max_pack_bytes) {
    pack_error(source, 1, "query pack exceeds 1 MiB");
  }
  if (!detail::valid_utf8(contents) || contents.find('\0') != std::string_view::npos) {
    pack_error(source, 1, "query pack must be valid UTF-8 without NUL bytes");
  }
  if (contents.substr(0, 3) == "\xef\xbb\xbf") {
    contents.remove_prefix(3);
  }

  std::size_t offset = 0;
  std::size_t line = 1;
  std::size_t start = std::string_view::npos;
  std::size_t start_line = 1;
  std::vector<PackQuery> queries;
  std::string id;
  std::optional<std::int64_t> expected_rows;
  const auto advance = [&](std::size_t next) {
    const auto consumed = contents.substr(offset, next - offset);
    line += static_cast<std::size_t>(std::count(consumed.begin(), consumed.end(), '\n'));
    offset = next;
  };
  while (offset < contents.size()) {
    const char token = contents[offset];
    const auto prefix = contents.substr(offset, 2);
    if (prefix == "--") {
      const auto end = std::min(contents.find('\n', offset + 2), contents.size());
      if (start == std::string_view::npos) {
        const auto comment = contents.substr(offset + 2, end - offset - 2);
        read_id(comment, id, source, line);
        if (check_expectations) {
          read_expect_rows(comment, expected_rows, source, line);
        }
      }
      advance(end);
      continue;
    }
    if (prefix == "/*") {
      const auto end = contents.find("*/", offset + 2);
      if (end == std::string_view::npos) {
        pack_error(source, line, "unterminated SQL comment");
      }
      advance(end + 2);
      continue;
    }
    if (whitespace.find(token) != std::string_view::npos) {
      advance(offset + 1);
      continue;
    }
    if (token == ';') {
      if (start != std::string_view::npos) {
        std::string statement(contents.substr(start, offset + 1 - start));
        if (sqlite3_complete(statement.c_str()) != 0) {
          append_statement(queries, std::move(statement), source, start_line, id, expected_rows);
          start = std::string_view::npos;
        }
      }
      advance(offset + 1);
      continue;
    }
    if (start == std::string_view::npos) {
      if (token == '.') {
        pack_error(source, line, "shell commands are not allowed in query packs");
      }
      start = offset;
      start_line = line;
    }
    if (token == '\'' || token == '"' || token == '[' || token == '`') {
      const auto end = quoted_end(contents, offset);
      if (end == std::string_view::npos) {
        pack_error(source, line, "unterminated SQL quote");
      }
      advance(end);
    } else {
      advance(offset + 1);
    }
  }
  if (start != std::string_view::npos) {
    append_statement(queries, std::string(contents.substr(start)), source, start_line, id,
                     expected_rows);
  } else if (!id.empty()) {
    pack_error(source, line, "query ID must precede a statement");
  } else if (expected_rows.has_value()) {
    pack_error(source, line, "row expectation must precede a statement");
  }
  return queries;
}

std::vector<PackQuery> read_query_pack(const std::filesystem::path &path, bool check_expectations) {
  std::ifstream stream(path, std::ios::binary);
  const auto source = path.string();
  if (!stream) {
    pack_error(source, 1, "could not open query pack");
  }
  std::string contents(max_pack_bytes + 1, '\0');
  stream.read(contents.data(), static_cast<std::streamsize>(contents.size()));
  contents.resize(static_cast<std::size_t>(stream.gcount()));
  if (contents.size() > max_pack_bytes) {
    pack_error(source, 1, "query pack exceeds 1 MiB");
  }
  if (stream.bad() || !stream.eof()) {
    pack_error(source, 1, "could not read query pack");
  }
  auto queries = parse_query_pack(contents, source, check_expectations);
  if (queries.empty()) {
    pack_error(source, 1, "query pack contains no statements");
  }
  return queries;
}

void run_query_pack(QueryEngine &engine, const Bindings &bindings,
                    const std::vector<PackQuery> &queries, std::size_t jobs,
                    const PackReceiver &receive) {
  if (jobs == 0 || jobs > max_pack_jobs) {
    throw std::invalid_argument("jobs must be between 1 and 8");
  }
  if (queries.size() > max_pack_queries) {
    throw std::invalid_argument("query pack exceeds 256 statements");
  }
  std::set<std::string> ids;
  for (std::size_t i = 0; i < queries.size(); ++i) {
    auto id = pack_query_id(queries[i], i);
    if (!valid_id(id)) {
      throw std::invalid_argument("invalid query ID: " + id);
    }
    if (!ids.insert(id).second) {
      throw std::invalid_argument("duplicate query ID: " + id);
    }
  }
  const auto workers = std::min(jobs, queries.size());
  if (workers < 2) {
    for (std::size_t i = 0; i < queries.size(); ++i) {
      receive(i, queries[i], execute(engine, bindings, queries[i]));
    }
    return;
  }

  std::vector<std::unique_ptr<QueryEngine>> readers;
  for (std::size_t slot = 0; slot < workers; ++slot) {
    readers.push_back(engine.reader());
  }
  std::vector<std::future<PackOutcome>> pending(workers);
  const auto start = [&](std::size_t slot, std::size_t query) {
    pending[slot] = std::async(std::launch::async, [&, slot, query] {
      return execute(*readers[slot], bindings, queries[query]);
    });
  };
  for (std::size_t i = 0; i < workers; ++i) {
    start(i, i);
  }
  for (std::size_t i = 0; i < queries.size(); ++i) {
    const auto slot = i % workers;
    auto outcome = pending[slot].get();
    if (i + workers < queries.size()) {
      start(slot, i + workers);
    }
    receive(i, queries[i], std::move(outcome));
  }
}
} // namespace sq
