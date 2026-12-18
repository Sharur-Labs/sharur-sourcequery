#pragma once

#include "model.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sq {
struct RuleFacts {
  Builtin builtin;
  std::optional<std::size_t> hop, fanout;
  std::string_view status, function, callee;
  std::optional<bool> crosses_module;
  std::string_view kind, input, path;
  // Keep partial RuleFacts initializers warning-free for non-arithmetic rules.
  std::string_view arithmetic{}, operation{}; // NOLINT(readability-redundant-member-init)
};

struct RuleNumber {
  enum class Comparison : std::uint8_t { equal, at_least, at_most };
  Comparison comparison;
  std::size_t value;
};

struct RuleStep {
  std::optional<Builtin> builtin;
  std::optional<RuleNumber> hop, fanout;
  std::optional<std::string> status, definition, function, callee, kind, input, path;
  std::optional<bool> crosses_module;
  std::optional<std::string> arithmetic, operation;
};

struct Rule : RuleStep {
  std::string name, message;
  std::vector<RuleStep> then;
};

[[nodiscard]] bool rule_matches(const RuleStep &step, const RuleFacts &facts);

// Throws std::invalid_argument with the file location of malformed syntax.
std::vector<Rule> parse_rules(std::string_view source, std::string_view path);
} // namespace sq
