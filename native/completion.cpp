#include "completion.hpp"

#include "cli.hpp"
#include "query_lexer.hpp"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <utility>

namespace sq {
namespace {
using detail::CompletionName;
using query_syntax::binding_name;
using query_syntax::digit;
constexpr std::string_view whitespace = " \t\r\n\f\v";
constexpr std::size_t max_suggestions = 32;

bool starts_with(std::string_view value, std::string_view prefix) {
  return value.substr(0, prefix.size()) == prefix;
}

char uppercase(char ch) { return ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch; }

bool keyword_prefix(std::string_view word, std::string_view prefix) {
  return prefix.size() <= word.size() &&
         std::equal(prefix.begin(), prefix.end(), word.begin(),
                    [](char a, char b) { return uppercase(a) == b; });
}

struct Token {
  std::string_view text;
  char quote = '\0';
  bool closed = false;
};

struct Input {
  std::vector<Token> previous;
  Token active;
  std::size_t begin;
  std::size_t end;
  bool in_comment = false;
};

Token read_token(std::string_view line, std::size_t begin) {
  const auto first = line[begin];
  constexpr std::string_view quotes = "'\"`[";
  if (quotes.find(first) != std::string_view::npos) {
    const char closing = first == '[' ? ']' : first;
    auto end = line.find(closing, begin + 1);
    while (end != std::string_view::npos) {
      if (first == '[' || end + 1 == line.size() || line[end + 1] != closing) {
        return {line.substr(begin, end + 1 - begin), first, true};
      }
      end = line.find(closing, end + 2);
    }
    return {line.substr(begin), first};
  }
  auto end = begin + 1;
  while (end < line.size() && whitespace.find(line[end]) == std::string_view::npos &&
         line[end] != ';' && quotes.find(line[end]) == std::string_view::npos &&
         line.substr(end, 2) != "--" && line.substr(end, 2) != "/*") {
    ++end;
  }
  return {line.substr(begin, end - begin)};
}

Input scan(std::string_view line, std::size_t cursor) {
  Input input{{}, {}, cursor, cursor};
  for (std::size_t i = 0; i <= cursor && i < line.size();) {
    if (whitespace.find(line[i]) != std::string_view::npos) {
      ++i;
      continue;
    }
    const bool line_comment = line.substr(i, 2) == "--";
    if (line_comment || line.substr(i, 2) == "/*") {
      const auto end = line_comment ? line.find_first_of("\r\n", i + 2) : line.find("*/", i + 2);
      if (end == std::string_view::npos) {
        input.in_comment = true;
        break;
      }
      i = line_comment ? end : end + 2;
      if (cursor < i) {
        input.in_comment = true;
        break;
      }
      continue;
    }
    if (line[i] == ';') {
      if (i == cursor) {
        break;
      }
      input.previous.clear();
      ++i;
      continue;
    }
    const auto token = read_token(line, i);
    const auto end = i + token.text.size();
    if (cursor <= end) {
      input.active = token;
      input.begin = i;
      input.end = end;
      break;
    }
    // No sourcequery statement has more tokens than this. Keep scanning for
    // the next semicolon without retaining the rest of arbitrary SQL input.
    if (input.previous.size() < 32) {
      input.previous.push_back(token);
    }
    i = end;
  }
  return input;
}

enum class Slot {
  none, number, bound_number, text, function, parameter, file, callee, language, location
};

struct Part {
  std::string_view word;
  Slot slot = Slot::none;
  bool optional = false;
};

using Syntax = std::initializer_list<Part>;
constexpr Part graph_limit{"LIMIT", Slot::bound_number};
constexpr Part graph_offset{"OFFSET", Slot::bound_number, true};
constexpr Part graph_json{"JSON"};
constexpr Part graph_file{"FILE", Slot::file, true};
constexpr Part graph_from{"FROM", Slot::bound_number};
constexpr Part graph_to{"TO", Slot::bound_number};
constexpr Part graph_around{"AROUND", Slot::bound_number};
constexpr Part graph_hops{"HOPS", Slot::bound_number, true};

constexpr Syntax syntax[] = {
    {{"ARITHMETIC"}, {"FILE", Slot::file, true}, {"LIMIT", Slot::number, true}},
    {{"DEFINITIONS", Slot::function}, {"FILE", Slot::file, true}, {"LIMIT", Slot::number, true}},
    {{"CALL"}, {"TO", Slot::callee}, {"FILE", Slot::file, true}, {"LIMIT", Slot::number, true}},
    {{"CALL"}, {"FROM", Slot::function}, {"FILE", Slot::file, true}, {"LIMIT", Slot::number, true}},
    {{"CALLS"}, {"TO", Slot::callee}, {"FILE", Slot::file, true}, {"LIMIT", Slot::number, true}},
    {{"CALLS"}, {"FROM", Slot::function}, {"FILE", Slot::file, true}, {"LIMIT", Slot::number, true}},
    {{"TRACE"},
     {"PARAMETER", Slot::parameter},
     {"IN", Slot::function, true},
     {"FILE", Slot::file, true},
     {"TO", Slot::callee, true}},
    {{"LIFECYCLE"},
     {"FROM", Slot::file},
     {"LINE", Slot::number},
     {"COLUMN", Slot::number},
     {"SYMBOL", Slot::text, true},
     {"DEPTH", Slot::number, true}},
    {{"LIFECYCLE"},
     {"FROM", Slot::file},
     {"LINE", Slot::number},
     {"COLUMN", Slot::number},
     {"SYMBOL", Slot::text, true},
     {"TO", Slot::file},
     {"LINE", Slot::number},
     {"COLUMN", Slot::number},
     {"SYMBOL", Slot::text, true},
     {"DEPTH", Slot::number, true}},
    {{"LOCATE", Slot::location}, {"LINE", Slot::number}},
    {{"OVERVIEW"}, {"SUMMARY"}},
    {{"OVERVIEW"}, {"LANGUAGE", Slot::language, true}, {"FILE", Slot::file, true}},
    {{"OVERVIEW"},
     {"LANGUAGE", Slot::language, true},
     {"FILE", Slot::file, true},
     {"LIMIT", Slot::number},
     {"OFFSET", Slot::number, true}},
    {{"GRAPH"}, {"FILES"}, graph_limit, graph_offset, graph_json},
    {{"GRAPH"}, {"FILES"}, graph_json},
    {{"GRAPH"}, {"FUNCTIONS"}, graph_file, graph_limit, graph_offset, graph_json},
    {{"GRAPH"}, {"FUNCTIONS"}, graph_file, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_from, graph_hops, graph_limit, graph_offset, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_from, graph_hops, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_to, graph_hops, graph_limit, graph_offset, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_to, graph_hops, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_around, graph_hops, graph_limit, graph_offset, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_around, graph_hops, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_limit, graph_offset, graph_json},
    {{"GRAPH"}, {"CALLS"}, graph_json},
    {{"GRAPH"}, graph_limit, graph_offset, graph_json},
    {{"GRAPH"}, graph_json},
    {{"DANGEROUS", Slot::text}},
    {{"SELECT"}},
    {{"WITH"}},
};

bool valid_value(Token token, Slot slot) {
  if (slot == Slot::number || slot == Slot::bound_number) {
    if (token.quote == '\0' && std::all_of(token.text.begin(), token.text.end(), digit)) {
      return true;
    }
    return slot == Slot::bound_number && starts_with(token.text, ":") &&
           binding_name(token.text.substr(1));
  }
  return (token.quote == '\'' && token.closed) ||
         (starts_with(token.text, ":") && binding_name(token.text.substr(1)));
}

struct Context {
  std::vector<std::string_view> words;
  Slot slot = Slot::none;
};

void match(Syntax parts, const std::vector<Token> &tokens, Context &context) {
  std::size_t i = 0;
  for (const auto &part : parts) {
    if (i == tokens.size()) {
      context.words.push_back(part.word);
      if (part.optional) {
        continue;
      }
      return;
    }
    const auto word = tokens[i].text;
    if (word.size() != part.word.size() || !keyword_prefix(part.word, word)) {
      if (part.optional) {
        continue;
      }
      return;
    }
    ++i;
    if (part.slot != Slot::none) {
      if (i == tokens.size()) {
        context.slot = part.slot;
        return;
      }
      if (!valid_value(tokens[i++], part.slot)) {
        return;
      }
    }
  }
}

void add(CompletionResult &result, std::string replacement, std::string display) {
  if (std::any_of(result.suggestions.begin(), result.suggestions.end(),
                  [&](const auto &item) { return item.replacement == replacement; })) {
    return;
  }
  if (result.suggestions.size() == max_suggestions) {
    result.incomplete = true;
  } else {
    result.suggestions.push_back({std::move(replacement), std::move(display)});
  }
}

void add_words(CompletionResult &result, std::string_view prefix,
               std::initializer_list<std::string_view> words) {
  for (const auto word : words) {
    if (starts_with(word, prefix)) {
      add(result, std::string(word), std::string(word));
    }
  }
}

enum class BindingSlot { name, text, number };

void add_bindings(CompletionResult &result, const Bindings &bindings, std::string_view prefix,
                  BindingSlot type) {
  auto i = bindings.lower_bound(std::string(prefix));
  for (int examined = 0; examined < 64 && i != bindings.end() && starts_with(i->first, prefix) &&
                         result.suggestions.size() < max_suggestions;
       ++i, ++examined) {
    const bool matches_type = type == BindingSlot::name ||
                              (type == BindingSlot::text &&
                               std::holds_alternative<std::string>(i->second)) ||
                              (type == BindingSlot::number &&
                               std::holds_alternative<std::int64_t>(i->second));
    if (i->first.size() <= 1024 && binding_name(i->first) && matches_type) {
      const auto name = type == BindingSlot::name ? i->first : ":" + i->first;
      add(result, name, name);
    }
  }
  result.incomplete |= i != bindings.end() && starts_with(i->first, prefix);
}

std::string unquote_prefix(Token token, std::string_view prefix) {
  if (prefix.empty() || token.quote != '\'') {
    return std::string(prefix);
  }
  const auto size = prefix.size() - (token.closed && prefix.size() == token.text.size() ? 2 : 1);
  const auto content = prefix.substr(1, size);
  std::string value;
  for (std::size_t i = 0; i < content.size(); ++i) {
    value += content[i];
    if (content[i] == '\'' && i + 1 < content.size() && content[i + 1] == '\'') {
      ++i;
    }
  }
  return value;
}

std::string quote(std::string_view value) {
  std::string result = "'";
  for (const char ch : value) {
    result += ch;
    if (ch == '\'') {
      result += ch;
    }
  }
  result += '\'';
  return result;
}

std::optional<CompletionName> indexed_name(Slot slot) {
  switch (slot) {
  case Slot::function:
    return CompletionName::function;
  case Slot::parameter:
    return CompletionName::parameter;
  case Slot::file:
    return CompletionName::file;
  case Slot::callee:
    return CompletionName::callee;
  case Slot::language:
    return CompletionName::language;
  default:
    return std::nullopt;
  }
}

void add_indexed(CompletionResult &result, std::string_view name, std::string_view marker = {}) {
  if (detail::safe_terminal_text(name)) {
    const auto value = std::string(marker) + std::string(name);
    add(result, quote(value), value);
  }
}
} // namespace

CompletionResult complete(std::string_view line, std::size_t cursor, const QueryEngine *engine,
                          const Bindings &bindings) {
  cursor = std::min(cursor, line.size());
  if (line.size() > QueryEngine::max_sql_bytes ||
      (cursor < line.size() && (line[cursor] & 0xc0) == 0x80)) {
    return {cursor, cursor, {}};
  }
  const auto input = scan(line, cursor);
  CompletionResult result{input.begin, input.end, {}};
  if (input.in_comment) {
    return result;
  }
  const auto prefix = line.substr(input.begin, cursor - input.begin);
  const auto first = line.find_first_not_of(whitespace);
  if (first != std::string_view::npos && line[first] == '.') {
    if (input.previous.empty()) {
      add_words(result, prefix,
                {".format", ".help", ".param", ".params", ".quit", ".reload", ".schema", ".unset"});
    } else if (input.previous.size() == 1 && input.previous.front().text == ".format") {
      add_words(result, prefix, {"classic", "tree"});
    } else if (input.previous.size() == 1 && input.previous.front().text == ".unset") {
      add_bindings(result, bindings, prefix, BindingSlot::name);
    }
    return result;
  }

  Context context;
  for (const auto &parts : syntax) {
    match(parts, input.previous, context);
  }
  for (const auto word : context.words) {
    if (keyword_prefix(word, prefix)) {
      add(result, std::string(word), std::string(word));
    }
  }
  if (context.slot != Slot::none && context.slot != Slot::number && starts_with(prefix, ":")) {
    const auto type = context.slot == Slot::bound_number ? BindingSlot::number : BindingSlot::text;
    add_bindings(result, bindings, prefix.substr(1), type);
  } else if (engine != nullptr &&
             (input.active.quote == '\0' || input.active.quote == '\'')) {
    const auto value = unquote_prefix(input.active, prefix);
    try {
      if (const auto kind = indexed_name(context.slot)) {
        const auto matches = engine->completion_names(*kind, value);
        result.incomplete |= matches.incomplete;
        for (const auto &name : matches.names) {
          add_indexed(result, name);
        }
      } else if (context.slot == Slot::location) {
        const bool marked_parameter = starts_with(value, ":");
        const auto parameter_prefix = std::string_view(value).substr(marked_parameter ? 1 : 0);
        const auto parameters = engine->completion_names(CompletionName::parameter, parameter_prefix);
        result.incomplete |= parameters.incomplete;
        if (marked_parameter) {
          for (const auto &name : parameters.names) {
            add_indexed(result, name, ":");
          }
        } else {
          const auto paths = engine->completion_names(CompletionName::file, value);
          result.incomplete |= paths.incomplete;
          // Both interpretations are useful before LINE. Alternate candidates
          // so a long list of one kind does not crowd out the other.
          for (std::size_t i = 0; i < std::max(paths.names.size(), parameters.names.size()); ++i) {
            if (i < paths.names.size()) {
              add_indexed(result, paths.names[i]);
            }
            if (i < parameters.names.size()) {
              add_indexed(result, parameters.names[i]);
            }
          }
        }
      }
    } catch (const QueryError &) {
      // Index metadata is optional while editing. The prompt stays usable.
      result.incomplete = true;
    }
  }
  return result;
}
} // namespace sq
