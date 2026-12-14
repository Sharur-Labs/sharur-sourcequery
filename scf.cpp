#include "scf.hpp"

#include <sstream>

std::string format_scf(const Scf &input) {
  std::ostringstream record;
  record << "{\n  filename: " << input.filename
         << ",\n  line_no: " << input.line_no
         << ",\n  fn_def: " << input.fn_def << ",\n  symbols: ";
  std::string_view separator;
  for (const auto symbol : input.symbols) {
    record << separator << symbol;
    separator = ", ";
  }
  record << "\n}\n";
  return record.str();
}
