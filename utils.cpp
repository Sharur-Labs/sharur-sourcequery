#include "utils.hpp"
#include "scf.hpp"

#include <filesystem>
#include <iostream>
#include <fstream>

namespace fs = std::filesystem;

std::vector<std::string> walk_dir(std::string_view dir) {
  std::vector<std::string> files;
  try {
    for (const auto &entry : fs::directory_iterator(dir)) {
      if (entry.is_regular_file()) {
        files.push_back(entry.path().filename().string());
      } else {
        walk_dir(entry.path().string());
      }
    }
  } catch (const fs::filesystem_error &e) {
    std::cerr << e.what() << "\n";
  }

  return files;
}

int write_output_file(Scf input, std::string_view _file) {
  const std::string formatted = format_scf(std::move(input));

  std::ofstream out((std::string(_file)), std::ios::app);
  if (!out.is_open()) {
    std::cerr << "Error: Could not open file" << "\n";
    return -1;
  }

  out << formatted;  

  out.close();
  return 0;
}
