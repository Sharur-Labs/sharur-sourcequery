#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sq {
struct RuleFacts {
  std::size_t hop, fanout;
  std::string_view status;
  std::optional<bool> crosses_module;
};

struct RuleNumber {
  enum class Comparison : std::uint8_t { equal, at_least, at_most };
  Comparison comparison;
  std::size_t value;

  [[nodiscard]] bool matches(std::size_t actual) const;
};

struct TraceRule {
  std::string name, message;
  std::optional<RuleNumber> hop, fanout;
  std::optional<std::string> status;
  std::optional<bool> crosses_module;

  [[nodiscard]] bool matches(const RuleFacts &facts) const;
};

// Throws std::invalid_argument with the file location of malformed syntax.
std::vector<TraceRule> parse_rules(std::string_view source, std::string_view path);
} // namespace sq
