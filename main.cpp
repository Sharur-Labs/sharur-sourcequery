#include "args.hpp"
#include "utils.hpp"
#include "scf.hpp"

#include <exception>
#include <iostream>

int main(int argc, char *argv[]) {
  try {
    Command cmd = parse_args(argc, argv);

    if (auto *srv = std::get_if<ServerMode>(&cmd)) {
      std::cout << "Starting server at host: " << srv->host
                << " at port: " << srv->port << "\n";
    } else if (auto *scf = std::get_if<ScfMode>(&cmd)) {
      std::cout << "Reading dir: " << scf->dir
                << " and outputting to: "
                << (scf->output_path.empty() ? "(unset)" : scf->output_path)
                << " with recursion depth: " << scf->recurse_depth << "\n";

      const std::vector<std::string> dirs = walk_dir(scf->dir);
    }
  } catch (const std::exception &e) {
    std::cerr << "Error: " << e.what() << "\n";
    return 1;
  }
}
