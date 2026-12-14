#pragma once

#include "model.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <variant>

struct sqlite3;

namespace sq {
using Blob = std::vector<unsigned char>;
using Value = std::variant<std::monostate, std::int64_t, double, std::string, Blob>;
using Bindings = std::map<std::string, Value>;
struct Result {
  Names columns;
  std::vector<std::vector<Value>> rows;
  bool truncated = false;
  bool cross_trace = false;
};
struct QueryError : std::runtime_error {
  using std::runtime_error::runtime_error;
};
class QueryEngine {
public:
  explicit QueryEngine(const std::vector<SourceFile> &files);
  ~QueryEngine();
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
  static constexpr int max_sql_bytes = 100'000;
  sqlite3 *db_ = nullptr;
};
} // namespace sq
