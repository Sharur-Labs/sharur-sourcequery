#pragma once

#include "model.hpp"
#include "rules.hpp"

#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string_view>

namespace sq {
int run(int argc, char **argv);
int run(int argc, char **argv, std::istream &input, std::ostream &output, std::ostream &errors,
        bool interactive = false);

struct RuleDiscovery {
  std::vector<Rule> &rules;
  std::ostream &errors;
};

std::vector<SourceFile> discover(const std::filesystem::path &path, std::ostream &errors,
                                 std::optional<RuleDiscovery> rule_discovery = std::nullopt);

namespace detail {
bool valid_utf8(std::string_view text);
std::string display_text(std::string_view text, std::size_t limit = 120);
void diagnostic(std::ostream &errors, std::string_view level, std::string_view message);
} // namespace detail
} // namespace sq
