#pragma once

#include "model.hpp"

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <string_view>

namespace sq {
int run(int argc, char **argv);
int run(int argc, char **argv, std::istream &input, std::ostream &output, std::ostream &errors,
        bool interactive = false);

// Provides the exact index-relative path and original bytes, in index order.
using SourceObserver = std::function<void(std::string_view, std::string_view)>;
std::vector<SourceFile> discover(const std::filesystem::path &path, std::ostream &errors,
                                 const SourceObserver &observe = {});

namespace detail {
bool valid_utf8(std::string_view text);
std::string display_text(std::string_view text, std::size_t limit = 120);
void diagnostic(std::ostream &errors, std::string_view level, std::string_view message);
} // namespace detail
} // namespace sq
