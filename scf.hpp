#pragma once

#include <string_view>
#include <vector>
#include <string>

// example Scf:
// {
//   filename: main.cpp,
//   line_no: 2,
//   fn_def: int main(),
//   symbols: malloc(), new(), delete() 
// }

struct Scf {
  std::string_view filename;
  // line_no is where the fn_def starts
  long line_no;
  std::string_view fn_def;
  // symbols is a list of internal symbols that are used within the function definition
  std::vector<std::string_view> symbols;
};

std::string format_scf(const Scf &input);
std::vector<Scf> o_create_scf(std::vector<std::string> dirs);
