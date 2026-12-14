#pragma once

#include "sql.hpp"

#include <filesystem>
#include <functional>

namespace sq {
inline constexpr std::size_t max_pack_jobs = 8;
inline constexpr std::size_t max_pack_queries = 256;

struct PackQuery {
  std::string sql;
  std::string source; // Empty for command-line queries.
  std::size_t line = 0;
  std::string id; // Optional explicit ID. Otherwise derived from input position.
  std::optional<std::int64_t> expected_rows = std::nullopt;
};
using PackOutcome = std::variant<Result, std::string>; // Error text in the second alternative.
using PackReceiver =
    std::function<void(std::size_t index, const PackQuery &query, PackOutcome outcome)>;

enum class PackStatus : std::uint8_t { ok, error, truncated };
enum class PackExpectationStatus : std::uint8_t { passed, failed, incomplete };

struct PackExpectation {
  PackExpectationStatus status;
  std::int64_t expected_rows;
  std::optional<std::int64_t> actual_rows;
  std::string_view reason; // Present for incomplete evidence.
};

struct PackCoverage {
  std::size_t indexed_files = 0;
  std::size_t parse_error_files = 0;
  std::size_t discovery_warnings = 0;
};

std::string pack_query_id(const PackQuery &query, std::size_t index);
PackStatus pack_status(const PackOutcome &outcome);
std::string_view pack_status_name(PackStatus status);
PackCoverage pack_coverage(const std::vector<SourceFile> &files, std::size_t discovery_warnings);
bool pack_coverage_complete(const PackCoverage &coverage);
void require_pack_expectations(const std::vector<PackQuery> &queries);
std::optional<PackExpectation> pack_expectation(const PackQuery &query, const PackOutcome &outcome,
                                                const PackCoverage &coverage);
std::string_view pack_expectation_status_name(PackExpectationStatus status);
std::string pack_expectation_message(const PackExpectation &expectation);

// Source identifies the script in parse diagnostics. Comments and empty statements are skipped.
std::vector<PackQuery> parse_query_pack(std::string_view contents, std::string_view source,
                                        bool check_expectations = false);
std::vector<PackQuery> read_query_pack(const std::filesystem::path &path,
                                       bool check_expectations = false);

// The caller owns the engine exclusively until this function returns. The receiver runs
// on the calling thread, in input order, with zero-based indices. Query failures are
// delivered to the receiver and do not stop remaining queries.
void run_query_pack(QueryEngine &engine, const Bindings &bindings,
                    const std::vector<PackQuery> &queries, std::size_t jobs,
                    const PackReceiver &receive);
} // namespace sq
