#include "utils.hpp"
#include "scf.hpp"

#include <filesystem>
#include <iostream>
#include <fstream>

namespace fs = std::filesystem;

std::vector<std::string> walk_dir(std::string_view dir) {
  std::vector<std::string> files;
  try {
    for (const auto &entry : fs::recursive_directory_iterator(
             dir, fs::directory_options::skip_permission_denied)) {
      if (!entry.is_symlink() && entry.is_regular_file()) {
        files.push_back(entry.path().lexically_relative(dir).string());
      }
    }
  } catch (const fs::filesystem_error &e) {
    std::cerr << e.what() << "\n";
  }

  return files;
}

int write_output_file(const Scf &input, std::string_view file) {
  std::ofstream out(std::string(file), std::ios::app);
  if (!out) {
    std::cerr << "Error: Could not open file\n";
    return -1;
  }

  out << format_scf(input);
  out.close();
  return out.fail() ? -1 : 0;
}
