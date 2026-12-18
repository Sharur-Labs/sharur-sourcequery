#include "cli.hpp"
#include "parser.hpp"
#include "source_cache.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <future>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace sq {
namespace fs = std::filesystem;
namespace {

constexpr std::size_t parallel_source_bytes = std::size_t{4} * 1024 * 1024;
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
                                      std::vector<std::string> *rule_paths,
                                      const DiscoveryOptions &options) {
  std::vector<std::string> paths;
  std::vector<fs::path> pending{root};
  while (!pending.empty()) {
    detail::check_cancelled(options.cancelled);
    auto directory = std::move(pending.back());
    pending.pop_back();
    std::error_code error;
    fs::directory_iterator entries(directory, error);
    if (error && directory == root) {
      throw fs::filesystem_error("cannot read index root", root, error);
    }
    const fs::directory_iterator end;
    for (; !error && entries != end; entries.increment(error)) {
      detail::check_cancelled(options.cancelled);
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

const char *read_file(const fs::path &path, std::string_view relative, std::string &source,
                      std::size_t limit, const std::function<bool()> &cancelled,
                      std::unique_lock<std::mutex> *large_source = nullptr) {
  if (!detail::valid_utf8(relative)) {
    return "path is not UTF-8";
  }
  std::ifstream stream(path, std::ios::binary);
  if (!stream) {
    return "cannot open file";
  }
  std::array<char, std::size_t{16} * 1024> buffer{};
  while (stream) {
    detail::check_cancelled(cancelled);
    const auto remaining = limit - source.size();
    const auto capacity = remaining < buffer.size() ? remaining + 1 : buffer.size();
    stream.read(buffer.data(), static_cast<std::streamsize>(capacity));
    const auto count = static_cast<std::size_t>(stream.gcount());
    if (count > remaining) {
      return "file exceeds the supported byte limit";
    }
    if (source.size() <= parallel_source_bytes &&
        count > parallel_source_bytes - source.size()) {
      if (large_source != nullptr) {
        large_source->lock();
        detail::check_cancelled(cancelled);
      }
      // Avoid repeated reallocations for large files, and reject files beyond
      // the limit before growing the buffer. Keep checking actual bytes read.
      std::error_code error;
      const auto size = fs::file_size(path, error);
      if (!error && size > limit) {
        return "file exceeds the supported byte limit";
      }
      if (!error && size > source.capacity()) {
        source.reserve(static_cast<std::size_t>(size));
      }
    }
    source.append(buffer.data(), count);
  }
  detail::check_cancelled(cancelled);
  if (stream.bad() || !stream.eof()) {
    return "cannot read file";
  }
  if (!detail::valid_utf8(source)) {
    return "source is not UTF-8";
  }
  return nullptr;
}

void load_rules(const fs::path &root, const std::vector<std::string> &paths,
                std::vector<Rule> &entries, std::ostream &errors,
                const DiscoveryOptions &options) {
  for (const auto &relative : paths) {
    detail::check_cancelled(options.cancelled);
    std::string source;
    if (const auto *reason =
            read_file(root / relative, relative, source, source.max_size(), options.cancelled)) {
      warn(errors, root, root / relative, reason);
      continue;
    }
    detail::check_cancelled(options.cancelled);
    try {
      auto parsed = parse_rules(source, relative);
      entries.insert(entries.end(), std::make_move_iterator(parsed.begin()),
                     std::make_move_iterator(parsed.end()));
    } catch (const std::invalid_argument &error) {
      detail::diagnostic(errors, "warning", error.what());
    }
  }
}
} // namespace

std::vector<SourceFile> discover(const fs::path &path, std::ostream &errors,
                                 std::vector<Rule> *rules, const SourceObserver &observe,
                                 const DiscoveryOptions &options) {
  detail::check_cancelled(options.cancelled);
  const auto root = fs::canonical(path);
  if (!fs::is_directory(root)) {
    throw std::runtime_error("expected a directory: " + root.generic_string());
  }

  std::vector<std::string> rule_paths;
  auto paths = list_sources(root, errors, rules != nullptr ? &rule_paths : nullptr, options);
  std::vector<Rule> discovered_rules;
  if (rules != nullptr) {
    std::sort(rule_paths.begin(), rule_paths.end(), path_less);
    load_rules(root, rule_paths, discovered_rules, errors, options);
  }
  // Only the owner of a path writes its output slot. Defer diagnostics until
  // after the workers join so both the index IDs and warnings stay ordered.
  std::vector<SourceFile> files(paths.size());
  std::vector<const char *> warnings(paths.size());
  std::atomic<std::size_t> next{0};
  std::mutex large_source_mutex;
  const auto parse = [&] {
    for (;;) {
      detail::check_cancelled(options.cancelled);
      const auto index = next.fetch_add(1, std::memory_order_relaxed);
      if (index >= paths.size()) {
        return;
      }
      // Hold the lock through parsing and source destruction for files that
      // grow past the parallel read size. Small files never acquire it.
      std::unique_lock<std::mutex> large_source(large_source_mutex, std::defer_lock);
      std::string source;
      auto &relative = paths[index];
      warnings[index] = read_file(root / relative, relative, source,
                                  std::min(max_source_bytes, source.max_size()), options.cancelled,
                                  &large_source);
      detail::check_cancelled(options.cancelled);
      if (warnings[index] == nullptr) {
        if (observe) {
          observe(relative, source);
          detail::check_cancelled(options.cancelled);
        }
        auto language = language_for(relative);
        if (options.cache != nullptr) {
          if (auto cached = options.cache->load(relative, language, source)) {
            files[index] = std::move(*cached);
            continue;
          }
        }
        files[index] = parse_file(std::move(relative), source, std::move(language));
        share_argument_source(files[index], source);
        detail::check_cancelled(options.cancelled);
        if (options.cache != nullptr) {
          const auto &file = files[index];
          options.cache->store(file, file.argument_source ? std::string_view(*file.argument_source)
                                                         : std::string_view(source));
        }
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
  detail::check_cancelled(options.cancelled);
  for (std::size_t i = 0; i < warnings.size(); ++i) {
    if (warnings[i] != nullptr) {
      warn(errors, root, root / paths[i], warnings[i]);
    }
  }
  files.erase(std::remove_if(files.begin(), files.end(),
                             [](const auto &file) { return file.path.empty(); }),
              files.end());
  if (rules != nullptr) {
    rules->insert(rules->end(), std::make_move_iterator(discovered_rules.begin()),
                  std::make_move_iterator(discovered_rules.end()));
  }
  return files;
}
} // namespace sq
