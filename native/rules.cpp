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

bool accepts_input(Builtin builtin) {
  return builtin == Builtin::trace || builtin == Builtin::locate || builtin == Builtin::lifecycle;
}

class RuleParser {
public:
  RuleParser(std::string_view source, std::string_view path)
      : source_(source), path_(path), lexer_(source) {}

  std::vector<Rule> parse() {
    if (const auto nul = source_.find('\0'); nul != std::string_view::npos) {
      fail(nul, "rule file must not contain NUL bytes");
    }
    std::vector<Rule> rules;
    for (auto start = lexer_.next(); start.kind != Kind::end; start = lexer_.next()) {
      require_keyword(start, "RULE");
      Rule rule;
      rule.name = read_text("rule name", 128);
      const auto when = lexer_.next();
      require_keyword(when, "WHEN");
      auto after = read_step(rule, true);
      check_fields(rule, rule.builtin, when.offset);
      while (keyword(after, "THEN")) {
        if (rule.builtin != Builtin::trace && rule.builtin != Builtin::lifecycle) {
          fail(after.offset, "THEN requires BUILTIN = 'TRACE' or 'LIFECYCLE' in WHEN");
        }
        if (rule.input) {
          fail(after.offset, "INPUT requires a rule without THEN");
        }
        const auto offset = after.offset;
        auto &step = rule.then.emplace_back();
        after = read_step(step, false);
        check_fields(step, rule.builtin, offset);
      }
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
  [[noreturn]] void fail(std::size_t offset, const std::string &message) const {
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
      if (result.ec == std::errc{} && result.ptr == end) {
        return {comparison, value};
      }
    }
    fail(number.offset, "expected a non-negative integer");
  }

  Builtin read_builtin() {
    constexpr std::array<std::pair<std::string_view, Builtin>, 7> builtins{{
        {"TRACE", Builtin::trace},
        {"LIFECYCLE", Builtin::lifecycle},
        {"LOCATE", Builtin::locate},
        {"CALLS TO", Builtin::calls_to},
        {"CALLS FROM", Builtin::calls_from},
        {"DEFINITIONS", Builtin::definitions},
        {"ARITHMETIC", Builtin::arithmetic},
    }};
    const auto token = lexer_.next();
    if (token.kind == Kind::text) {
      const auto name = unquote(token);
      for (const auto &[spelling, builtin] : builtins) {
        if (spelling == name) {
          return builtin;
        }
      }
    }
    fail(token.offset, "expected 'TRACE', 'LIFECYCLE', 'LOCATE', 'CALLS TO', 'CALLS FROM', "
                       "'DEFINITIONS' or 'ARITHMETIC'");
  }

  bool read_boolean() {
    const auto token = lexer_.next();
    if (keyword(token, "TRUE") || keyword(token, "FALSE")) {
      return keyword(token, "TRUE");
    }
    fail(token.offset, "expected TRUE or FALSE");
  }

  Token read_step(RuleStep &step, bool first) {
    read_condition(step, first);
    auto after = lexer_.next();
    while (keyword(after, "AND")) {
      read_condition(step, first);
      after = lexer_.next();
    }
    return after;
  }

  void check_fields(const RuleStep &step, std::optional<Builtin> builtin,
                    std::size_t offset) const {
    if ((step.arithmetic || step.operation) && builtin && *builtin != Builtin::arithmetic) {
      fail(offset, "ARITHMETIC and OPERATION require the ARITHMETIC builtin");
    }
    if (step.kind && builtin && *builtin != Builtin::lifecycle) {
      fail(offset, "KIND requires the LIFECYCLE builtin");
    }
    if (step.input && builtin && !accepts_input(*builtin)) {
      fail(offset, "INPUT requires the TRACE, LOCATE or LIFECYCLE builtin");
    }
  }

  void read_condition(RuleStep &step, bool first) {
    const auto field = lexer_.next();
    const bool hop = keyword(field, "HOP");
    if (hop || keyword(field, "FANOUT")) {
      auto &predicate = hop ? step.hop : step.fanout;
      require_unused(field, predicate.has_value());
      predicate = read_number(lexer_.next());
      return;
    }
    if (keyword(field, "BUILTIN")) {
      if (!first) {
        fail(field.offset, "BUILTIN can appear only in WHEN");
      }
      require_unused(field, step.builtin.has_value());
      require_equal();
      step.builtin = read_builtin();
      return;
    }
    if (keyword(field, "CROSSES_MODULE")) {
      require_unused(field, step.crosses_module.has_value());
      require_equal();
      step.crosses_module = read_boolean();
      return;
    }
    constexpr std::array<std::pair<std::string_view, std::optional<std::string> RuleStep::*>, 9>
        text_fields{{{"STATUS", &RuleStep::status},
                     {"DEFINITION", &RuleStep::definition},
                     {"FUNCTION", &RuleStep::function},
                     {"CALLEE", &RuleStep::callee},
                     {"KIND", &RuleStep::kind},
                     {"INPUT", &RuleStep::input},
                     {"ARITHMETIC", &RuleStep::arithmetic},
                     {"OPERATION", &RuleStep::operation},
                     {"PATH", &RuleStep::path}}};
    for (const auto &[name, member] : text_fields) {
      if (keyword(field, name)) {
        if (member == &RuleStep::input && !first) {
          fail(field.offset, "INPUT requires a rule without THEN");
        }
        require_unused(field, (step.*member).has_value());
        require_equal();
        step.*member = read_text(name, 1024);
        return;
      }
    }
    fail(field.offset, "expected BUILTIN, HOP, FANOUT, STATUS, CROSSES_MODULE, DEFINITION, "
                       "FUNCTION, CALLEE, KIND, INPUT, ARITHMETIC, OPERATION or PATH");
  }

  void require_equal() {
    const auto op = lexer_.next();
    if (op.text != "=") {
      fail(op.offset, "expected '='");
    }
  }

  void require_unused(Token field, bool used) const {
    if (used) {
      fail(field.offset, std::string(field.text) + " can appear once per rule step");
    }
  }

  std::string_view source_, path_;
  Lexer lexer_;
};
bool number_matches(const RuleNumber &test, std::optional<std::size_t> actual) {
  if (!actual) {
    return false;
  }
  switch (test.comparison) {
  case Comparison::equal:
    return *actual == test.value;
  case Comparison::at_least:
    return *actual >= test.value;
  case Comparison::at_most:
    return *actual <= test.value;
  }
  return false;
}
} // namespace

bool rule_matches(const RuleStep &step, const RuleFacts &facts) {
  return (!step.builtin || *step.builtin == facts.builtin) &&
         (!step.hop || number_matches(*step.hop, facts.hop)) &&
         (!step.fanout || number_matches(*step.fanout, facts.fanout)) &&
         (!step.status || *step.status == facts.status) &&
         (!step.function || *step.function == facts.function) &&
         (!step.callee || *step.callee == facts.callee) &&
         (!step.definition ||
          (facts.builtin == Builtin::definitions && *step.definition == facts.function)) &&
         (!step.crosses_module || step.crosses_module == facts.crosses_module) &&
         (!step.kind || (facts.builtin == Builtin::lifecycle && *step.kind == facts.kind)) &&
         (!step.input || (accepts_input(facts.builtin) && !facts.input.empty() &&
                          (*step.input == "*" || *step.input == facts.input))) &&
         (!step.arithmetic || (facts.builtin == Builtin::arithmetic &&
                               *step.arithmetic == facts.arithmetic)) &&
         (!step.operation || (facts.builtin == Builtin::arithmetic &&
                              *step.operation == facts.operation)) &&
         (!step.path || *step.path == facts.path);
}

std::vector<Rule> parse_rules(std::string_view source, std::string_view path) {
  return RuleParser(source, path).parse();
}
} // namespace sq
