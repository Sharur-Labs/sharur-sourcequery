#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace sq {
struct Result;

inline constexpr int default_context_radius = 3;
inline constexpr int max_context_radius = 20;

// Built during discovery, then shared read-only by the index and its readers.
class SourceContext {
public:
  void capture(std::string_view path, std::string_view source);
  [[nodiscard]] Result read(std::string_view path, std::int64_t line, int radius) const;

private:
  std::map<std::string, std::string, std::less<>> sources_;
  std::size_t source_bytes_ = 0;
};
} // namespace sq
