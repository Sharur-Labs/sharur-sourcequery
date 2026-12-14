#pragma once

#include "model.hpp"
#include <string_view>
#include <tree_sitter/api.h>

namespace sq {
void extract_script(SourceFile &file, TSNode root, std::string_view source);
void extract_compiled(SourceFile &file, TSNode root, std::string_view source);
} // namespace sq
