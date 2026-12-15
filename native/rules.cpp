#include "rules.hpp"

#include "query_lexer.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <stdexcept>
#include <utility>

namespace sq {
namespace {
using query_syntax::keyword;
using query_syntax::Kind;
using query_syntax::Lexer;
using query_syntax::Token;
using query_syntax::unquote;
using Comparison = RuleNumber::Comparison;

class RuleParser {
public:
  RuleParser(std::string_view source, std::string_view path)
      : source_(source), path_(path), lexer_(source) {}

  std::vector<TraceRule> parse() {
    if (const auto nul = source_.find('\0'); nul != std::string_view::npos) {
      fail(nul, "rule file must not contain NUL bytes");
    }
    std::vector<TraceRule> rules;
    for (auto start = lexer_.next(); start.kind != Kind::end; start = lexer_.next()) {
      require_keyword(start, "RULE");
      TraceRule rule;
      rule.name = read_text("rule name", 128);
      require_keyword(lexer_.next(), "WHEN");
      Token after;
      do {
        read_condition(rule);
        after = lexer_.next();
      } while (keyword(after, "AND"));
      require_keyword(after, "EMIT");
      rule.message = read_text("rule message", 1024);
      const auto end = lexer_.next();
      if (end.text != ";") {
        fail(end.offset, "expected ';' after rule message");
      }
      rules.push_back(std::move(rule));
    }
    return rules;
  }

private:
  [[noreturn]] void fail(std::size_t offset, std::string message) const {
    const auto prefix = source_.substr(0, offset);
    const auto line = std::count(prefix.begin(), prefix.end(), '\n') + 1;
    const auto newline = prefix.rfind('\n');
    const auto column = offset - (newline == std::string_view::npos ? 0 : newline + 1) + 1;
    throw std::invalid_argument(std::string(path_) + ':' + std::to_string(line) + ':' +
                                std::to_string(column) + ": " + message);
  }

  void require_keyword(Token token, std::string_view expected) const {
    if (!keyword(token, expected)) {
      fail(token.offset, "expected " + std::string(expected));
    }
  }

  std::string read_text(std::string_view label, std::size_t max_bytes) {
    const auto text = lexer_.next();
    if (text.kind != Kind::text) {
      fail(text.offset, "expected a single-quoted " + std::string(label));
    }
    auto value = unquote(text);
    if (value.empty() || value.size() > max_bytes) {
      fail(text.offset, std::string(label) + " must contain 1 to " + std::to_string(max_bytes) +
                            " bytes");
    }
    return value;
  }

  Comparison read_comparison(Token op) {
    if (op.text == "=") {
      return Comparison::equal;
    }
    if (op.text == ">" || op.text == "<") {
      const auto suffix = lexer_.next();
      if (suffix.text == "=" && suffix.offset == op.offset + 1) {
        return op.text == ">" ? Comparison::at_least : Comparison::at_most;
      }
    }
    fail(op.offset, "expected '=', '>=' or '<='");
  }

  RuleNumber read_number(Token op) {
    const auto comparison = read_comparison(op);
    const auto number = lexer_.next();
    if (number.kind == Kind::integer) {
      std::size_t value = 0;
      const auto *end = number.text.data() + number.text.size();
      const auto result = std::from_chars(number.text.data(), end, value);
      if (result.ec == std::errc{} && result.ptr == end && value > 0) {
        return {comparison, value};
      }
    }
    fail(number.offset, "expected a positive integer");
  }

  std::string read_status() {
    constexpr std::array<std::string_view, 6> statuses{
        "resolved", "terminal", "cycle", "unresolved", "unsupported", "ambiguous"};
    const auto token = lexer_.next();
    if (token.kind == Kind::text) {
      auto status = unquote(token);
      if (std::find(statuses.begin(), statuses.end(), status) != statuses.end()) {
        return status;
      }
    }
    fail(token.offset, "expected 'resolved', 'terminal', 'cycle', 'unresolved', 'unsupported' or "
                       "'ambiguous'");
  }

  bool read_boolean() {
    const auto token = lexer_.next();
    if (keyword(token, "TRUE") || keyword(token, "FALSE")) {
      return keyword(token, "TRUE");
    }
    fail(token.offset, "expected TRUE or FALSE");
  }

  void read_condition(TraceRule &rule) {
    const auto field = lexer_.next();
    const bool hop = keyword(field, "HOP");
    if (hop || keyword(field, "FANOUT")) {
      auto &predicate = hop ? rule.hop : rule.fanout;
      require_unused(field, predicate.has_value());
      predicate = read_number(lexer_.next());
      return;
    }
    const bool status = keyword(field, "STATUS");
    if (!status && !keyword(field, "CROSSES_MODULE")) {
      fail(field.offset, "expected HOP, FANOUT, STATUS or CROSSES_MODULE");
    }
    require_unused(field, status ? rule.status.has_value() : rule.crosses_module.has_value());
    const auto op = lexer_.next();
    if (op.text != "=") {
      fail(op.offset, "expected '='");
    }
    if (status) {
      rule.status = read_status();
    } else {
      rule.crosses_module = read_boolean();
    }
  }

  void require_unused(Token field, bool used) const {
    if (used) {
      fail(field.offset, std::string(field.text) + " can appear once per rule");
    }
  }

  std::string_view source_, path_;
  Lexer lexer_;
};
} // namespace

bool RuleNumber::matches(std::size_t actual) const {
  switch (comparison) {
  case Comparison::equal:
    return actual == value;
  case Comparison::at_least:
    return actual >= value;
  case Comparison::at_most:
    return actual <= value;
  }
  return false;
}

bool TraceRule::matches(const RuleFacts &facts) const {
  return (!hop || hop->matches(facts.hop)) && (!fanout || fanout->matches(facts.fanout)) &&
         (!status || *status == facts.status) &&
         (!crosses_module || crosses_module == facts.crosses_module);
}

std::vector<TraceRule> parse_rules(std::string_view source, std::string_view path) {
  return RuleParser(source, path).parse();
}
} // namespace sq
