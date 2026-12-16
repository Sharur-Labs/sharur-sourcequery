#pragma once

#include "model.hpp"
#include "rules.hpp"

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <stdexcept>
#include <string_view>

namespace sq {
class LineEditor;
class SourceCache;

int run(int argc, char **argv);
int run(int argc, char **argv, std::istream &input, std::ostream &output, std::ostream &errors,
        bool interactive = false, LineEditor *editor = nullptr);

// Runs on discovery workers. Both views expire when the callback returns.
using SourceObserver = std::function<void(std::string_view relative, std::string_view bytes)>;

class DiscoveryCancelled : public std::runtime_error {
public:
  DiscoveryCancelled() : std::runtime_error("Indexing cancelled") {}
};

struct DiscoveryOptions {
  SourceCache *cache = nullptr;
  // Can run concurrently on discovery workers. Once cancelled, keep returning true.
  std::function<bool()> cancelled;
};

std::vector<SourceFile> discover(const std::filesystem::path &path, std::ostream &errors,
                                 std::vector<Rule> *rules = nullptr,
                                 const SourceObserver &observe = {},
                                 const DiscoveryOptions &options = {});

namespace detail {
inline constexpr std::size_t display_text_limit = 120;
bool valid_utf8(std::string_view text);
bool safe_terminal_text(std::string_view text);
std::string display_text(std::string_view text, std::size_t limit = display_text_limit);
void diagnostic(std::ostream &errors, std::string_view level, std::string_view message);
} // namespace detail
} // namespace sq
