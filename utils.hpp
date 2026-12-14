#pragma once

#include "scf.hpp"

#include <vector>
#include <string_view>

std::vector<std::string> walk_dir(std::string_view dir);
int write_output_file(const Scf &input, std::string_view file);
