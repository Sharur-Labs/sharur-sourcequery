#include "cli.hpp"
#include "parser.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <future>
#include <iterator>
#include <stdexcept>
#include <thread>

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

std::vector<std::string> list_sources(const fs::path &root, std::ostream &errors,
                                      std::vector<std::string> *rule_paths) {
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
      } else if (fs::is_regular_file(status)) {
        if (rule_paths != nullptr && path.extension() == ".sq") {
          rule_paths->push_back(path.lexically_relative(root).generic_string());
        } else if (!language_for(path.filename().string()).empty()) {
          paths.push_back(path.lexically_relative(root).generic_string());
        }
      }
    }
    if (error) {
      warn(errors, root, directory, error.message());
    }
  }
  std::sort(paths.begin(), paths.end(), path_less);
  return paths;
}

const char *read_file(const fs::path &root, const std::string &relative, std::string &source) {
  if (!detail::valid_utf8(relative)) {
    return "path is not UTF-8";
  }
  std::ifstream stream(root / relative, std::ios::binary);
  if (!stream) {
    return "cannot open file";
  }
  std::array<char, std::size_t{16} * 1024> buffer{};
  while (stream && source.size() <= max_source_bytes) {
    const auto capacity = std::min(buffer.size(), max_source_bytes + 1 - source.size());
    stream.read(buffer.data(), static_cast<std::streamsize>(capacity));
    source.append(buffer.data(), static_cast<std::size_t>(stream.gcount()));
  }
  if (source.size() > max_source_bytes) {
    return "file exceeds 4 MiB";
  }
  if (stream.bad() || !stream.eof()) {
    return "cannot read file";
  }
  if (!detail::valid_utf8(source)) {
    return "source is not UTF-8";
  }
  return nullptr;
}

void load_rules(const fs::path &root, const std::vector<std::string> &paths,
                RuleDiscovery discovery) {
  for (const auto &relative : paths) {
    std::string source;
    if (const auto *reason = read_file(root, relative, source)) {
      warn(discovery.errors, root, root / relative, reason);
      continue;
    }
    try {
      auto parsed = parse_rules(source, relative);
      auto &entries = discovery.rules;
      entries.insert(entries.end(), std::make_move_iterator(parsed.begin()),
                     std::make_move_iterator(parsed.end()));
    } catch (const std::invalid_argument &error) {
      detail::diagnostic(discovery.errors, "warning", error.what());
    }
  }
}
} // namespace

std::vector<SourceFile> discover(const fs::path &path, std::ostream &errors,
                                 std::optional<RuleDiscovery> rule_discovery) {
  const auto root = fs::canonical(path);
  if (!fs::is_directory(root)) {
    throw std::runtime_error("expected a directory: " + root.generic_string());
  }

  std::vector<std::string> rule_paths;
  auto paths = list_sources(root, errors, rule_discovery ? &rule_paths : nullptr);
  if (rule_discovery) {
    std::sort(rule_paths.begin(), rule_paths.end(), path_less);
    load_rules(root, rule_paths, *rule_discovery);
  }
  // Only the owner of a path writes its output slot. Defer diagnostics until
  // after the workers join so both the index IDs and warnings stay ordered.
  std::vector<SourceFile> files(paths.size());
  std::vector<const char *> warnings(paths.size());
  std::atomic<std::size_t> next{0};
  const auto parse = [&] {
    for (;;) {
      const auto index = next.fetch_add(1, std::memory_order_relaxed);
      if (index >= paths.size()) {
        return;
      }
      std::string source;
      auto &relative = paths[index];
      warnings[index] = read_file(root, relative, source);
      if (warnings[index] == nullptr) {
        auto language = language_for(relative);
        files[index] = parse_file(std::move(relative), source, std::move(language));
      }
    }
  };

  // Each parser owns its current tree. Keep the number of simultaneous
  // large trees bounded and avoid starting threads for small checkouts.
  const auto workers = std::min<std::size_t>({4, std::thread::hardware_concurrency(),
                                               paths.size() / 32});
  std::vector<std::future<void>> tasks;
  for (std::size_t i = 1; i < workers; ++i) {
    try {
      tasks.push_back(std::async(std::launch::async, parse));
    } catch (const std::system_error &error) {
      if (error.code() != std::errc::resource_unavailable_try_again) {
        throw;
      }
      break; // The calling thread can always drain the remaining paths.
    }
  }
  parse();
  for (auto &task : tasks) {
    task.get();
  }
  for (std::size_t i = 0; i < warnings.size(); ++i) {
    if (warnings[i] != nullptr) {
      warn(errors, root, root / paths[i], warnings[i]);
    }
  }
  files.erase(std::remove_if(files.begin(), files.end(),
                             [](const auto &file) { return file.path.empty(); }),
              files.end());
  return files;
}
} // namespace sq
