#pragma once

#include "extract.hpp"

namespace sq {
// A canonical dotted spelling, or an empty string for an unrelated expression.
std::string js_reference(TSNode node, const std::vector<TSNode> &ancestors,
                         std::string_view source);
} // namespace sq
