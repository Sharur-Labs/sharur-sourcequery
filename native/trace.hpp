#pragma once

#include "lifecycle.hpp"
#include "sql.hpp"

#include <optional>

namespace sq {
struct LifecycleQuery {
  LifecycleAnchor source, destination;
  std::size_t depth = 32;
};
std::optional<LifecycleQuery> compile_lifecycle(std::string_view input, const Bindings &parameters);

struct TraceQuery {
  std::string sql;
  Bindings bindings;
  Builtin builtin = Builtin::none;
  bool full_text = false;
  // Optional views into immutable, process-lifetime lookup plans.
  std::string_view probe_sql{};
  std::string_view ordered_sql{};
  bool seek_overview = false;
};

std::optional<TraceQuery> compile_navigation(std::string_view input, const Bindings &parameters,
                                             bool file_ids_in_path_order = false);
TraceQuery compile_parameter_trace(std::int64_t id);
std::optional<TraceQuery> compile_trace(std::string_view input, const Bindings &parameters);
std::optional<TraceQuery> compile_locate(std::string_view input, const Bindings &parameters);
} // namespace sq
