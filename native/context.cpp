#include "context.hpp"
#include "sql.hpp"

#include <algorithm>
#include <limits>

namespace sq {
namespace {
constexpr std::size_t max_snapshot_bytes = std::size_t{8} * 1024 * 1024;
constexpr std::size_t max_file_bytes = std::size_t{512} * 1024;
constexpr std::size_t max_files = 1024;
constexpr std::size_t max_line_bytes = 512;

std::size_t preview_bytes(std::string_view line) {
  if (line.size() <= max_line_bytes) {
    return line.size();
  }
  auto end = max_line_bytes;
  while (end > 0 && (static_cast<unsigned char>(line[end]) & 0xc0U) == 0x80U) {
    --end;
  }
  return end;
}
} // namespace

void SourceContext::capture(std::string_view path, std::string_view source) {
  if (sources_.size() >= max_files || source.size() > max_file_bytes ||
      source.size() > max_snapshot_bytes - source_bytes_) {
    return;
  }
  if (sources_.try_emplace(std::string(path), source).second) {
    source_bytes_ += source.size();
  }
}

Result SourceContext::read(std::string_view path, std::int64_t line, int radius) const {
  if (line < 1 || line > std::numeric_limits<int>::max() || radius < 0 ||
      radius > max_context_radius) {
    throw QueryError("Invalid source context line or radius.");
  }
  const auto file = sources_.find(path);
  if (file == sources_.end()) {
    throw QueryError("This indexed file was outside the source context capture limits.");
  }

  const std::string_view bytes = file->second;
  const auto first = std::max<std::int64_t>(1, line - radius);
  const auto last = line + radius;
  Result result;
  result.source_context = true;
  result.columns = {"line", "source", "selected", "clipped"};
  std::size_t start = 0;
  std::int64_t number = 1;
  for (; number <= last; ++number) {
    const auto end = bytes.find('\n', start);
    if (number >= first) {
      auto text = bytes.substr(start, end == std::string_view::npos ? end : end - start);
      if (end != std::string_view::npos && !text.empty() && text.back() == '\r') {
        text.remove_suffix(1);
      }
      const auto count = preview_bytes(text);
      result.rows.push_back({number, std::string(text.substr(0, count)),
                             static_cast<std::int64_t>(number == line),
                             static_cast<std::int64_t>(count < text.size())});
    }
    if (end == std::string_view::npos) {
      break;
    }
    start = end + 1;
  }
  if (number < line) {
    throw QueryError("The requested line is outside the captured file.");
  }
  return result;
}
} // namespace sq
