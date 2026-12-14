#pragma once

#include "sql.hpp"

#include <optional>

namespace sq {
struct TraceQuery;
TraceQuery compile_origin_trace(std::int64_t parameter_id, int depth);

struct TraceQuery {
  std::string sql;
  Bindings bindings;
  bool cross_trace;
};

std::optional<TraceQuery> compile_navigation(std::string_view input, const Bindings &parameters);
std::optional<TraceQuery> compile_trace(std::string_view input, const Bindings &parameters);
std::optional<TraceQuery> compile_locate(std::string_view input, const Bindings &parameters);
} // namespace sq
