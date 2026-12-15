#pragma once

#include <cstddef>
#include <cstdint>

namespace sq::detail {
inline constexpr std::size_t max_varint_bytes = 5;
inline constexpr unsigned int varint_payload = 0x7f;
inline constexpr unsigned int varint_continuation = 0x80;

// Encode seven bits per byte, least significant first. Callers provide
// enough space for a full uint32_t and decode only internally encoded data.
inline char *encode_varint(char *out, std::uint32_t value) {
  while (value >= varint_continuation) {
    *out++ = static_cast<char>((value & varint_payload) | varint_continuation);
    value >>= 7;
  }
  *out++ = static_cast<char>(value);
  return out;
}

inline std::uint32_t decode_varint(const char *&cursor) {
  std::uint32_t result = 0;
  unsigned int shift = 0;
  for (;;) {
    const auto byte = static_cast<unsigned char>(*cursor++);
    result |= static_cast<std::uint32_t>(byte & varint_payload) << shift;
    if (byte < varint_continuation) {
      return result;
    }
    shift += 7;
  }
}
} // namespace sq::detail
