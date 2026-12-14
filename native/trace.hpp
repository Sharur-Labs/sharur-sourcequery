#pragma once

#include "sql.hpp"

#include <optional>

namespace sq {
struct TraceQuery {
  std::string sql;
  Bindings bindings;
  bool cross_trace;
};

TraceQuery compile_origin_trace(std::int64_t parameter_id, int depth);
std::optional<TraceQuery> compile_trace(std::string_view input, const Bindings &parameters);
} // namespace sq
