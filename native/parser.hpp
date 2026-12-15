#pragma once

#include "model.hpp"

#include <algorithm>
#include <limits>
#include <string_view>

namespace sq {
// Tree-sitter uses 32-bit byte offsets. The index stores one-based lines and
// columns as int, so even a file consisting of one line must fit.
inline constexpr auto max_source_bytes = static_cast<std::size_t>(
    std::min<std::uintmax_t>(std::numeric_limits<int>::max() - 1,
                            std::numeric_limits<ByteOffset>::max()));

std::string language_for(std::string_view path); // empty if unsupported
SourceFile parse_file(std::string path, std::string_view source, std::string language);
void retain_argument_prefix(Argument &argument);
void share_argument_source(SourceFile &file, std::string &source);
} // namespace sq
