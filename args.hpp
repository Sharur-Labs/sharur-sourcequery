#pragma once

#include <string_view>
#include <variant>

struct ServerMode {
  std::string_view host = "127.0.0.1";
  int port = 8000;
};

struct ScfMode {
  std::string_view dir = ".";
  // This should be `current_working_dir.scf`
  std::string_view output_path;
  // recurse depth is 0 by default, so it will continue to find functions that originate from
  // main for as long as main doesn't return in other words, 0 means as long as their are functions
  // to find
  int recurse_depth = 0;
};

using Command = std::variant<ServerMode, ScfMode>;

Command parse_args(int argc, char** argv);
