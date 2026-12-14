#pragma once

#include <iosfwd>

namespace sq {
struct Result;

void print_tree(std::ostream &output, const Result &result);
} // namespace sq
