#pragma once

#include "sql.hpp"

#include <string_view>

namespace sq {
// Look up defensive migration guidance for one exact API name.
[[nodiscard]] Result api_reference(std::string_view name);
} // namespace sq
