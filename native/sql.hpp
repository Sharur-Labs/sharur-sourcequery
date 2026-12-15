#pragma once

#include "model.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <variant>

struct sqlite3;

namespace sq {
using Blob = std::vector<unsigned char>;
using Value = std::variant<std::monostate, std::int64_t, double, std::string, Blob>;
using Bindings = std::map<std::string, Value>;
struct TraceRow {
  std::int64_t origin_id = 0;
  std::int64_t origin_line = 0;
  std::int64_t origin_column = 0;
  std::int64_t call_column = 0;
  std::string argument_path; // Slash-separated index argument IDs from the first hop.
  std::string parent_chain;  // Display labels for earlier hops, if any.
};
struct Result {
  Names columns;
  std::vector<std::vector<Value>> rows;
  bool truncated = false;
  bool cross_trace = false;
  bool trace = false;
  bool trace_limited = false;       // LIMIT 0 was requested, or a positive limit hid further rows.
  std::vector<TraceRow> trace_rows; // Aligned with rows for TRACE commands.
  bool full_text = false;          // Preserve complete text cells when rendering navigation output.
};
struct QueryError : std::runtime_error {
  using std::runtime_error::runtime_error;
};
namespace detail {
enum class CompletionName;
struct CompletionMatches;
}
struct CompletionResult;
class QueryEngine {
public:
  explicit QueryEngine(std::vector<SourceFile> files);
  ~QueryEngine();
  // Create readers before dispatch. Give each worker its own connection.
  [[nodiscard]] std::unique_ptr<QueryEngine> reader() const;
  // Parameter IDs belong to the current index.
  Result trace_parameter(std::int64_t parameter_id, int depth);
  QueryEngine(const QueryEngine &) = delete;
  QueryEngine &operator=(const QueryEngine &) = delete;
  QueryEngine(QueryEngine &&) = delete;
  QueryEngine &operator=(QueryEngine &&) = delete;
  // Resolve an offline reference query, or return nullopt for index-backed queries.
  [[nodiscard]] static std::optional<Result> reference(std::string_view input,
                                                       const Bindings &parameters = {});
  Result query(std::string_view sql, const Bindings &parameters = {});
  [[nodiscard]] static std::string schema();

private:
  friend CompletionResult complete(std::string_view, std::size_t, const QueryEngine *,
                                   const Bindings &);
  [[nodiscard]] detail::CompletionMatches completion_names(detail::CompletionName kind,
                                                            std::string_view prefix) const;
  static constexpr int max_sql_bytes = 100'000;
  struct Lifetime;
  std::shared_ptr<Lifetime> lifetime_;
  struct Storage;
  struct ReaderTag {};
  QueryEngine(ReaderTag, const QueryEngine &source);
  void protect();
  std::shared_ptr<Storage> storage_;
  sqlite3 *db_ = nullptr;
};
} // namespace sq
