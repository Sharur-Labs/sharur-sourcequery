#pragma once

#include "varint.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sq {
// Right-hand sides usually reference just one or two short names. Keeping
// length-prefixed bytes together lets them fit in a single small string.
// Iteration borrows from this record, never from the parser or source file.
class Identifiers {
public:
  Identifiers() = default;
  Identifiers(const std::vector<std::string> &names) {
    for (const auto &name : names) {
      append(name);
    }
  }
  Identifiers(std::initializer_list<std::string_view> names) {
    for (const auto name : names) {
      append(name);
    }
  }

  void append(std::string_view name) {
    if (name.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("Identifier exceeds the source byte range.");
    }
    std::array<char, detail::max_varint_bytes> bytes{};
    auto *const end = detail::encode_varint(bytes.data(), static_cast<std::uint32_t>(name.size()));
    // A borrowed name can point into this list. If the prefix could force a
    // reallocation, finish the record before modifying the backing string.
    const auto prefix = static_cast<std::size_t>(end - bytes.data());
    if (name.size() + prefix > data_.capacity() - data_.size()) {
      std::string record(bytes.data(), end);
      record.append(name);
      data_.append(record);
    } else {
      data_.append(bytes.data(), end);
      data_.append(name);
    }
  }

  class Iterator {
  public:
    using iterator_category = std::input_iterator_tag;
    using difference_type = std::ptrdiff_t;
    using value_type = std::string_view;
    using reference = value_type;
    using pointer = void;

    explicit Iterator(const char *cursor) : cursor_(cursor) {}
    bool operator==(Iterator other) const { return cursor_ == other.cursor_; }
    bool operator!=(Iterator other) const { return !(*this == other); }
    std::string_view operator*() const {
      const char *name = cursor_;
      const auto size = detail::decode_varint(name);
      return {name, size};
    }
    Iterator &operator++() {
      const auto length = detail::decode_varint(cursor_);
      cursor_ += length;
      return *this;
    }
    // Match the standard input iterator postfix signature.
    Iterator operator++(int) { // NOLINT(cert-dcl21-cpp)
      const auto previous = *this;
      ++*this;
      return previous;
    }

  private:
    const char *cursor_;
  };

  [[nodiscard]] Iterator begin() const { return Iterator(data_.data()); }
  [[nodiscard]] Iterator end() const { return Iterator(data_.data() + data_.size()); }
  [[nodiscard]] bool empty() const { return data_.empty(); }
  [[nodiscard]] bool single() const { return !empty() && std::next(begin()) == end(); }
  [[nodiscard]] std::string_view front() const { return *begin(); }
  bool operator==(const std::vector<std::string> &names) const {
    return std::equal(begin(), end(), names.begin(), names.end());
  }

private:
  std::string data_;
};
} // namespace sq
