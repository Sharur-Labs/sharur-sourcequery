#include "syntax.hpp"

namespace sq {
// Functions are emitted in source order. Record the nearest enclosing
// definition so a site following a nested declaration returns to its parent.
void link_scopes(SourceFile &file) {
  std::uint32_t parent = 0;
  for (auto &fn : file.functions) {
    if (!fn.syntax_end) continue;
    while (parent && file.functions[parent - 1].syntax_end <= fn.syntax_end) {
      parent = file.functions[parent - 1].syntax_parent;
    }
    fn.syntax_parent = parent;
    parent = static_cast<std::uint32_t>(&fn - file.functions.data() + 1);
  }
}

void fact(SourceFile &file, std::string_view table, TSNode node,
          std::initializer_list<FactValue> fields, const Function *owner) {
  const auto start = ts_node_start_point(node);
  const auto index = owner ? static_cast<std::uint32_t>(owner - file.functions.data() + 1) : 0;
  SyntaxFact row{std::string(table), index, int(start.row) + 1, int(start.column) + 1, {}};
  row.fields.reserve(fields.size());
  for (const auto &field : fields) {
    row.fields.push_back(field.data);
  }
  file.facts.push_back(std::move(row));
}

void fact(SourceFile &file, std::string_view table, TSNode node,
          std::initializer_list<FactValue> fields) {
  const auto start = ts_node_start_point(node);
  const auto position = std::pair{int(start.row) + 1, int(start.column) + 1};
  auto it = std::upper_bound(file.functions.begin(), file.functions.end(), position,
                             [](auto pos, const Function &fn) {
                               return pos < std::pair{fn.line, fn.column};
                             });
  while (it != file.functions.begin()) {
    --it;
    if (it->syntax_end > ts_node_start_byte(node)) {
      return fact(file, table, node, fields, &*it);
    }
    it = file.functions.begin() + it->syntax_parent;
  }
  fact(file, table, node, fields, nullptr);
}
} // namespace sq
