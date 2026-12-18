#pragma once

#include "sql.hpp"

#include <limits>

namespace sq {
inline constexpr auto graph_unreachable = std::numeric_limits<std::size_t>::max();
// Distances are indexed by function ID minus one. Functions beyond hops and
// all functions for an absent focus have distance graph_unreachable.
[[nodiscard]] std::vector<std::size_t> graph_distances(const CodeGraph &graph,
                                                       std::uint32_t focus, std::size_t hops);
[[nodiscard]] Result query_graph(const QueryEngine &engine, std::string_view sql,
                                 const Bindings &parameters);
// Standalone graph queries can read the parsed snapshot without creating a
// relational index. IDs and rows follow the same order as QueryEngine.
[[nodiscard]] Result query_snapshot_graph(const std::vector<SourceFile> &snapshot,
                                          std::string_view sql, const Bindings &parameters);
} // namespace sq
