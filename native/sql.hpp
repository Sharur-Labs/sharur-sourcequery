#pragma once

#include "cancellation.hpp"
#include "model.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <variant>

struct sqlite3;

namespace sq {
struct CodeGraph;
using Blob = std::vector<unsigned char>;
using Value = std::variant<std::monostate, std::int64_t, double, std::string, Blob>;
using Bindings = std::map<std::string, Value>;
struct SourcePosition {
  std::int64_t line, column;
};
struct TraceRow {
  std::int64_t origin_id = 0;
  std::int64_t origin_line = 0;
  std::int64_t origin_column = 0;
  std::int64_t call_column = 0;
  std::string argument_path; // Slash-separated index argument IDs from the first hop.
  std::string parent_chain;  // Display labels for earlier hops, if any.
  std::int64_t origin_parameter_line = 0;
  std::int64_t origin_parameter_column = 0;
  std::int64_t argument_line = 0;
  std::int64_t argument_column = 0;
  std::int64_t target_parameter_column = 0;
  std::vector<SourcePosition> alias_sites = {}; // Same order as the names in via.
};
struct TraceCallerSite {
  std::string function_name, path;
  std::int64_t argument_position;
  std::string argument_preview;
  std::int64_t argument_line, argument_column;
};
struct Result {
  Names columns;
  std::vector<std::vector<Value>> rows;
  bool truncated = false;
  bool trace = false;
  std::vector<TraceRow> trace_rows; // Aligned with rows for TRACE commands.
  Builtin builtin = Builtin::none;
  bool full_text = false; // Preserve complete text cells when rendering navigation output.
  bool graph_json = false;
  std::size_t graph_offset = 0;
};
struct QueryError : std::runtime_error {
  using std::runtime_error::runtime_error;
};
namespace detail {
enum class CompletionName;
struct CompletionMatches;
}
struct CompletionResult;
enum class CallGraphIndex { disabled, enabled };

class QueryEngine {
public:
  explicit QueryEngine(std::vector<SourceFile> files,
                       const std::function<bool()> &cancelled = {},
                       CallGraphIndex call_graph = CallGraphIndex::disabled);
  ~QueryEngine();
  // Create readers before dispatch. Give each worker its own connection.
  [[nodiscard]] std::unique_ptr<QueryEngine> reader() const;
  [[nodiscard]] std::shared_ptr<const CodeGraph> code_graph() const;
  QueryEngine(const QueryEngine &) = delete;
  QueryEngine &operator=(const QueryEngine &) = delete;
  QueryEngine(QueryEngine &&) = delete;
  QueryEngine &operator=(QueryEngine &&) = delete;
  // Resolve an offline reference query, or return nullopt for index-backed queries.
  [[nodiscard]] static std::optional<Result> reference(std::string_view input,
                                                       const Bindings &parameters = {});
  Result query(std::string_view sql, const Bindings &parameters = {});
  // Follow one indexed parameter, independent of same-named overloads.
  [[nodiscard]] Result trace_parameter(std::int64_t id);
  // Direct call arguments resolved to a TRACE origin, in source order.
  [[nodiscard]] std::vector<TraceCallerSite> trace_callers(std::int64_t origin_id);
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
  struct NavigationCache;
  struct OverviewOffsets;
  struct ReaderTag {};
  QueryEngine(ReaderTag, const QueryEngine &source);
  void protect();
  Result navigate(std::string_view sql, const Bindings &parameters, bool trace = false);
  std::shared_ptr<Storage> storage_;
  std::shared_ptr<const OverviewOffsets> overview_offsets_;
  std::unique_ptr<NavigationCache> navigation_cache_;
  sqlite3 *db_ = nullptr;
};
} // namespace sq
