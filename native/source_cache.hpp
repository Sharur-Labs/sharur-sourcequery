#pragma once

#include "model.hpp"

#include <filesystem>

namespace sq {

// An optional repository-scoped cache of parser output, before index construction
// consumes it. Entries contain the original source bytes. Use an application-owned
// cache directory. Reads and writes are best-effort and can run on discovery workers.
class SourceCache {
public:
  SourceCache(std::filesystem::path cache_directory,
              const std::filesystem::path &canonical_root);

  [[nodiscard]] std::optional<SourceFile> load(std::string_view relative_path,
                                               std::string_view language,
                                               std::string_view source) const;
  void store(const SourceFile &file, std::string_view source) const;

private:
  [[nodiscard]] std::filesystem::path entry_path(std::string_view relative_path) const;

  std::filesystem::path directory_;
  std::string root_;
};

} // namespace sq
