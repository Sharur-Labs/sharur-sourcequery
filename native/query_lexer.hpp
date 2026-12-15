#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace sq::query_syntax {
enum class Kind : std::uint8_t { end, word, text, binding, integer, punctuation };

struct Token {
  Kind kind;
  std::string_view text;
  std::size_t offset;
};

inline bool word_start(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

inline bool digit(char ch) { return ch >= '0' && ch <= '9'; }

inline bool word_char(char ch) { return word_start(ch) || digit(ch); }

inline bool binding_name(std::string_view name) {
  return !name.empty() && word_start(name.front()) &&
         std::all_of(name.begin() + 1, name.end(), word_char);
}

class Lexer {
public:
  explicit Lexer(std::string_view input) : input_(input), size_(input.size()) {}

  Token next() {
    skip_trivia();
    if (input_.empty()) {
      return {Kind::end, {}, size_};
    }
    const auto first = input_.front();
    if (first == '\'') {
      return quoted();
    }
    if (digit(first)) {
      return consume_while(Kind::integer, 1, digit);
    }
    if (word_start(first)) {
      return consume_while(Kind::word, 1, word_char);
    }
    if (first == ':' && input_.size() > 1 && word_start(input_[1])) {
      return consume_while(Kind::binding, 2, word_char);
    }
    return consume(Kind::punctuation, 1);
  }

private:
  Token consume(Kind kind, std::size_t size) {
    Token token{kind, input_.substr(0, size), size_ - input_.size()};
    input_.remove_prefix(size);
    return token;
  }

  Token consume_while(Kind kind, std::size_t size, bool (*accept)(char)) {
    while (size < input_.size() && accept(input_[size])) {
      ++size;
    }
    return consume(kind, size);
  }

  Token quoted() {
    auto quote = input_.find('\'', 1);
    while (quote != std::string_view::npos) {
      const auto next = quote + 1;
      if (next == input_.size() || input_[next] != '\'') {
        return consume(Kind::text, next);
      }
      quote = input_.find('\'', next + 1);
    }
    return consume(Kind::punctuation, input_.size());
  }

  void skip_trivia() {
    while (!input_.empty()) {
      if (std::isspace(static_cast<unsigned char>(input_.front())) != 0) {
        input_.remove_prefix(1);
      } else if (input_.substr(0, 2) == "--") {
        const auto end = input_.find_first_of("\r\n", 2);
        input_.remove_prefix(std::min(end, input_.size()));
      } else if (input_.substr(0, 2) == "/*") {
        const auto end = input_.find("*/", 2);
        if (end == std::string_view::npos) {
          return;
        }
        input_.remove_prefix(end + 2);
      } else {
        return;
      }
    }
  }

  std::string_view input_;
  std::size_t size_;
};

inline bool keyword(Token token, std::string_view expected) {
  return token.kind == Kind::word &&
         std::equal(token.text.begin(), token.text.end(), expected.begin(), expected.end(),
                    [](char actual, char upper) {
                      return std::toupper(static_cast<unsigned char>(actual)) == upper;
                    });
}

inline std::string unquote(Token token) {
  const auto text = token.text.substr(1, token.text.size() - 2);
  std::string value;
  value.reserve(text.size());
  for (std::size_t index = 0; index < text.size(); ++index) {
    value += text[index];
    if (text[index] == '\'') {
      ++index;
    }
  }
  return value;
}
} // namespace sq::query_syntax
