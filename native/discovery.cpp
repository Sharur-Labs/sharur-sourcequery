#include "cli.hpp"
#include "parser.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>

namespace sq {
namespace fs = std::filesystem;
namespace {

constexpr std::size_t max_source_bytes = std::size_t{4} * 1024 * 1024;
constexpr std::array<std::string_view, 10> skipped_directories = {
    ".git",        ".hg",   ".svn", ".venv",        "venv",
    "__pycache__", "build", "dist", "node_modules", "target"};

void warn(std::ostream &errors, const fs::path &root, const fs::path &path,
          std::string_view reason) {
  detail::diagnostic(errors, "warning",
                     "skipping " + path.lexically_relative(root).generic_string() + ": " +
                         std::string(reason));
}

// Preserve filesystem::path ordering for the index IDs while storing only the
// relative spelling of each path. Compare complete components before descending.
bool path_less(std::string_view left, std::string_view right) {
  for (;;) {
    const auto left_end = left.find('/');
    const auto right_end = right.find('/');
    const int order = left.substr(0, left_end).compare(right.substr(0, right_end));
    if (order != 0) {
      return order < 0;
    }
    if (left_end == std::string_view::npos || right_end == std::string_view::npos) {
      return left_end == std::string_view::npos && right_end != std::string_view::npos;
    }
    left.remove_prefix(left_end + 1);
    right.remove_prefix(right_end + 1);
  }
}

std::vector<std::string> list_sources(const fs::path &root, std::ostream &errors) {
  std::vector<std::string> paths;
  std::vector<fs::path> pending{root};
  while (!pending.empty()) {
    auto directory = std::move(pending.back());
    pending.pop_back();
    std::error_code error;
    fs::directory_iterator entries(directory, error);
    if (error && directory == root) {
      throw fs::filesystem_error("cannot read index root", root, error);
    }
    const fs::directory_iterator end;
    for (; !error && entries != end; entries.increment(error)) {
      std::error_code status_error;
      const fs::path &path = entries->path();
      const auto status = entries->symlink_status(status_error);
      if (status_error) {
        warn(errors, root, path, status_error.message());
      } else if (fs::is_directory(status)) {
        const auto name = path.filename().string();
        if (std::find(skipped_directories.begin(), skipped_directories.end(), name) ==
            skipped_directories.end()) {
          pending.push_back(path);
        }
      } else if (fs::is_regular_file(status) && !language_for(path.filename().string()).empty()) {
        paths.push_back(path.lexically_relative(root).generic_string());
      }
    }
    if (error) {
      warn(errors, root, directory, error.message());
    }
  }
  std::sort(paths.begin(), paths.end(), path_less);
  return paths;
}

} // namespace

std::vector<SourceFile> discover(const fs::path &path, std::ostream &errors) {
  const auto root = fs::canonical(path);
  if (!fs::is_directory(root)) {
    throw std::runtime_error("expected a directory: " + root.generic_string());
  }

  std::vector<SourceFile> files;
  std::array<char, std::size_t{16} * 1024> buffer{};
  auto paths = list_sources(root, errors);
  files.reserve(paths.size());
  for (auto &relative : paths) {
    const auto source_path = root / relative;
    if (!detail::valid_utf8(relative)) {
      warn(errors, root, source_path, "path is not UTF-8");
      continue;
    }
    std::ifstream stream(source_path, std::ios::binary);
    if (!stream) {
      warn(errors, root, source_path, "cannot open file");
      continue;
    }
    std::string source;
    while (stream && source.size() <= max_source_bytes) {
      const auto capacity = std::min(buffer.size(), max_source_bytes + 1 - source.size());
      stream.read(buffer.data(), static_cast<std::streamsize>(capacity));
      source.append(buffer.data(), static_cast<std::size_t>(stream.gcount()));
    }

    if (source.size() > max_source_bytes) {
      warn(errors, root, source_path, "file exceeds 4 MiB");
    } else if (stream.bad() || !stream.eof()) {
      warn(errors, root, source_path, "cannot read file");
    } else if (!detail::valid_utf8(source)) {
      warn(errors, root, source_path, "source is not UTF-8");
    } else {
      auto language = language_for(relative);
      files.push_back(parse_file(std::move(relative), source, std::move(language)));
    }
  }
  return files;
}
} // namespace sq
