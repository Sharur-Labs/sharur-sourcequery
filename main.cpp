#include "args.hpp"
#include "native/cli.hpp"
#include "utils.hpp"

#include <algorithm>
#include <array>
#include <string_view>

#include <exception>
#include <iostream>

namespace {
bool legacy_mode(int argc, char **argv) {
  if (argc < 2)
    return false;
  const std::string_view first(argv[1]);
  // Keep the original C++ spellings while accepting -p NAME=VALUE in the shell.
  if (first == "-p")
    return argc < 3 || std::string_view(argv[2]).find('=') == std::string_view::npos;
  if (first == "-h")
    return argc > 2;
  constexpr std::array<std::string_view, 8> flags{
      "--host", "--port", "-d", "--input-dir", "-o", "--output-path", "-r", "--recurse-depth"};
  return std::find(flags.begin(), flags.end(), first) != flags.end();
}
} // namespace

int main(int argc, char *argv[]) {
  if (!legacy_mode(argc, argv))
    return sq::run(argc, argv);
  try {
    Command cmd = parse_args(argc, argv);

    if (auto *srv = std::get_if<ServerMode>(&cmd)) {
      std::cout << "Starting server at host: " << srv->host << " at port: " << srv->port << "\n";
    } else if (auto *scf = std::get_if<ScfMode>(&cmd)) {
      std::cout << "Reading dir: " << scf->dir << " and outputting to: "
                << (scf->output_path.empty() ? "(unset)" : scf->output_path)
                << " with recursion depth: " << scf->recurse_depth << "\n";

      const std::vector<std::string> dirs = walk_dir(scf->dir);
    }
  } catch (const std::exception &e) {
    std::cerr << "Error: " << e.what() << "\n";
    return 1;
  }
}
