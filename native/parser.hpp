#pragma once

#include "model.hpp"
#include <string_view>

namespace sq {
std::string language_for(std::string_view path); // empty if unsupported
SourceFile parse_file(std::string path, std::string_view source, std::string language);
} // namespace sq
