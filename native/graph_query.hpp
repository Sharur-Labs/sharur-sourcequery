#pragma once

#include "sql.hpp"

namespace sq {
[[nodiscard]] Result query_graph(const QueryEngine &engine, std::string_view sql,
                                 const Bindings &parameters);
} // namespace sq
