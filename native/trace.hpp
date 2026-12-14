#pragma once

#include "lifecycle.hpp"
#include "sql.hpp"

#include <optional>

namespace sq {
struct TraceQuery;
TraceQuery compile_origin_trace(std::int64_t parameter_id, int depth);
struct ContextQuery {
  std::string path;
  std::int64_t line;
  int radius;
};
std::optional<ContextQuery> compile_context(std::string_view input, const Bindings &parameters);
struct LifecycleQuery {
  LifecycleAnchor source, destination;
  std::size_t depth = 32;
};
std::optional<LifecycleQuery> compile_lifecycle(std::string_view input, const Bindings &parameters);

struct TraceQuery {
  std::string sql;
  Bindings bindings;
  bool cross_trace;
};

std::optional<TraceQuery> compile_navigation(std::string_view input, const Bindings &parameters);
std::optional<TraceQuery> compile_trace(std::string_view input, const Bindings &parameters);
std::optional<TraceQuery> compile_locate(std::string_view input, const Bindings &parameters);
} // namespace sq
