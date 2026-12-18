#pragma once

#include "extract.hpp"

namespace sq {
inline std::string_view text(std::string_view source, TSNode node) {
  if (ts_node_is_null(node)) return {};
  const auto start = ts_node_start_byte(node);
  return source.substr(start, ts_node_end_byte(node) - start);
}

// Values are copied before Tree-sitter releases the file. SQLite applies the
// declared affinity to integer flags during insertion.
struct FactValue {
  std::optional<std::string> data;
  FactValue(std::nullptr_t) {}
  FactValue(int flag) : data(std::to_string(flag)) {}
  FactValue(std::string_view value) : data(value) {}
  FactValue(const std::string &value) : data(value) {}
  FactValue(const char *value) : data(value) {}
};

void fact(SourceFile &file, std::string_view table, TSNode node,
          std::initializer_list<FactValue> fields, const Function *owner);
void fact(SourceFile &file, std::string_view table, TSNode node,
          std::initializer_list<FactValue> fields);

void python_defs(SourceFile &, TSNode, std::string_view);
void brackets(SourceFile &, TSNode, std::string_view);
void annotations(SourceFile &, TSNode, std::string_view);
void go_slices(SourceFile &, TSNode, std::string_view);
void ruby_macros(SourceFile &, TSNode, std::string_view);
void rust_ops(SourceFile &, TSNode, std::string_view);
void rust_unsafe(SourceFile &, TSNode, std::string_view);
void cpp_tags(SourceFile &, TSNode, std::string_view);
void cpp_guards(SourceFile &, TSNode, std::string_view);
void link_scopes(SourceFile &);
} // namespace sq
