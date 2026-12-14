#include "args.hpp"

#include <optional>
#include <stdexcept>
#include <string_view>

Command parse_args(int argc, char **argv) {
  std::optional<int> port;
  std::optional<int> recurse_depth;
  std::optional<std::string_view> host;
  std::optional<std::string_view> dir;
  std::optional<std::string_view> output_path;

  for (int i{1}; i < argc; ++i) {
    const std::string_view arg(argv[i]);

    if (arg == "-h" || arg == "--host") {
      if (++i >= argc)
        throw std::runtime_error("-h requires a host number to be passed");
      host = argv[i];
    } else if (arg == "-p" || arg == "--port") {
      if (++i >= argc)
        throw std::runtime_error("-p requires a port string to be passed");
      port = std::stoi(std::string(argv[i]));
    } else if (arg == "-d" || arg == "--input-dir") {
      if (++i >= argc)
        throw std::runtime_error("-d requires an input directory to be passed");
      dir = argv[i];
    } else if (arg == "-o" || arg == "--output-path") {
      if (++i >= argc)
        throw std::runtime_error("-o required an output path to be passed");
      output_path = argv[i];
    } else if (arg == "-r" || arg == "--recurse-depth") {
      if (++i >= argc)
        throw std::runtime_error("-r requires an output depth to be passed");
      recurse_depth = std::stoi(std::string(argv[i]));
    } else {
      throw std::runtime_error("Unknown argument:" + std::string(arg));
    }
  }

  if (output_path.has_value() || dir.has_value()) {
    if (host.has_value() || port.has_value()) {
      throw std::runtime_error("Cannot use host and port arguments in ScfMode");
    }

    const ScfMode defaults{};
    return ScfMode{dir.value_or(defaults.dir),
                   output_path.value_or(defaults.output_path),
                   recurse_depth.value_or(defaults.recurse_depth)};
  }

  ServerMode srv;
  if (host)
    srv.host = *host;
  if (port)
    srv.port = *port;
  return srv;
}
