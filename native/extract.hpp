#pragma once

#include "model.hpp"
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <tree_sitter/api.h>
#include <utility>

namespace sq {
void extract_script(SourceFile &file, TSNode root, std::string_view source);
void extract_compiled(SourceFile &file, TSNode root, std::string_view source);
void extract_csharp(SourceFile &file, TSNode root, std::string_view source);
void extract_java(SourceFile &file, TSNode root, std::string_view source);
void extract_ruby(SourceFile &file, TSNode root, std::string_view source);

namespace syntax {

class Cursor {
public:
  explicit Cursor(TSNode root) : cursor_(ts_tree_cursor_new(root)) {}
  ~Cursor() { ts_tree_cursor_delete(&cursor_); }
  Cursor(const Cursor &) = delete;
  Cursor &operator=(const Cursor &) = delete;

  bool first_child() { return ts_tree_cursor_goto_first_child(&cursor_); }
  bool next_sibling() { return ts_tree_cursor_goto_next_sibling(&cursor_); }
  void parent() { ts_tree_cursor_goto_parent(&cursor_); }
  [[nodiscard]] TSNode node() const { return ts_tree_cursor_current_node(&cursor_); }
  [[nodiscard]] std::string_view field_name() const {
    const char *name = ts_tree_cursor_current_field_name(&cursor_);
    return name == nullptr ? std::string_view{} : std::string_view(name);
  }

private:
  TSTreeCursor cursor_;
};

// Keep the ancestor path as the cursor walks. Tree-sitter's ts_node_parent
// starts its search at the tree root, which repeatedly scans wide sibling lists.
template <typename Visitor> void walk(TSNode root, Visitor visit) {
  if (ts_node_is_null(root)) {
    return;
  }
  Cursor cursor(root);
  std::vector<TSNode> ancestors;
  for (;;) {
    const auto node = cursor.node();
    if ((!ts_node_is_named(node) || visit(node, ancestors)) && cursor.first_child()) {
      ancestors.push_back(node);
      continue;
    }
    while (!ancestors.empty() && !cursor.next_sibling()) {
      cursor.parent();
      ancestors.pop_back();
    }
    if (ancestors.empty()) {
      break;
    }
  }
}

inline TSNode parent(const std::vector<TSNode> &ancestors) {
  return ancestors.empty() ? TSNode{} : ancestors.back();
}

inline TSNode parent_below(TSNode root, TSNode node) {
  while (!ts_node_eq(root, node)) {
    const auto next = ts_node_child_with_descendant(root, node);
    if (ts_node_eq(next, node)) {
      return root;
    }
    if (ts_node_is_null(next)) {
      break;
    }
    root = next;
  }
  return {};
}

} // namespace syntax

namespace lifecycle_syntax {

inline std::string_view kind(TSNode node) {
  return ts_node_is_null(node) ? std::string_view{} : ts_node_type(node);
}

inline bool among_kinds(std::string_view type, std::initializer_list<std::string_view> types) {
  return std::find(types.begin(), types.end(), type) != types.end();
}

inline bool among(TSNode node, std::initializer_list<std::string_view> types) {
  return among_kinds(kind(node), types);
}

inline TSNode child(TSNode node, std::string_view name) {
  return ts_node_is_null(node)
             ? TSNode{}
             : ts_node_child_by_field_name(node, name.data(), static_cast<uint32_t>(name.size()));
}

inline BranchArm arm(TSNode control, TSNode body, std::string_view label,
                     std::uint32_t exhaustive_arms = 0) {
  const auto point = ts_node_start_point(body);
  return {ts_node_start_byte(control),
          ts_node_start_byte(body),
          ts_node_end_byte(body),
          static_cast<int>(point.row) + 1,
          static_cast<int>(point.column) + 1,
          exhaustive_arms,
          label};
}

inline std::optional<std::pair<TSNode, TSNode>> conditional_values(TSNode node) {
  if (!among(node, {"conditional_expression", "ternary_expression"})) {
    return std::nullopt;
  }
  auto yes = child(node, "consequence");
  auto no = child(node, "alternative");
  if (ts_node_is_null(child(node, "condition"))) {
    // Python writes the value, condition, and alternative in that order
    // without assigning field names to the three expressions.
    unsigned expressions = 0;
    for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index) {
      const auto expression = ts_node_named_child(node, index);
      if (kind(expression) == "comment") {
        continue;
      }
      if (expressions == 0) {
        yes = expression;
      } else if (expressions == 2) {
        no = expression;
      }
      ++expressions;
    }
    if (expressions != 3) {
      return std::nullopt;
    }
  }
  if (ts_node_is_null(yes) || ts_node_is_null(no)) {
    return std::nullopt;
  }
  return std::pair{yes, no};
}

template <typename Visitor> void returned_expressions(TSNode value, Visitor visit) {
  std::vector<TSNode> pending{value};
  while (!pending.empty()) {
    auto expression = pending.back();
    pending.pop_back();
    while (kind(expression) == "parenthesized_expression") {
      TSNode inner{};
      for (uint32_t index = 0; index < ts_node_named_child_count(expression); ++index) {
        const auto candidate = ts_node_named_child(expression, index);
        if (!among(candidate, {"comment", "line_comment", "block_comment"})) {
          inner = candidate;
          break;
        }
      }
      expression = inner;
    }
    if (const auto choices = conditional_values(expression)) {
      pending.push_back(choices->second);
      pending.push_back(choices->first);
    } else {
      visit(expression);
    }
  }
}

inline std::uint32_t exhaustive_if_arms(TSNode node) {
  const auto alternative = child(node, "alternative");
  if (ts_node_is_null(alternative)) {
    return 0;
  }
  if (kind(alternative) != "elif_clause") {
    return 2;
  }
  // Python exposes each elif and else directly on the same if statement.
  std::uint32_t arms = 1;
  for (uint32_t index = 0; index < ts_node_named_child_count(node); ++index) {
    const auto clause = ts_node_named_child(node, index);
    if (kind(clause) == "elif_clause") {
      ++arms;
    } else if (kind(clause) == "else_clause") {
      return arms + 1;
    }
  }
  return 0;
}

inline std::optional<BranchArm> branch_arm(TSNode parent, TSNode node, TSNode grandparent) {
  const auto parent_kind = kind(parent);
  const auto node_kind = kind(node);
  const bool conditional =
      among_kinds(parent_kind, {"conditional_expression", "ternary_expression"});
  if (conditional || among_kinds(parent_kind, {"if_statement", "if_expression"})) {
    if (ts_node_eq(node, child(parent, "consequence"))) {
      return arm(parent, node, "if", exhaustive_if_arms(parent));
    }
    if (node_kind == "elif_clause") {
      return arm(parent, node, "elif", exhaustive_if_arms(parent));
    }
    if (node_kind == "else_clause" || ts_node_eq(node, child(parent, "alternative"))) {
      return arm(parent, node, "else", exhaustive_if_arms(parent));
    }
  }
  if (conditional) {
    if (const auto choices = conditional_values(parent)) {
      if (ts_node_eq(node, choices->first)) {
        return arm(parent, node, "if", 2);
      }
      if (ts_node_eq(node, choices->second)) {
        return arm(parent, node, "else", 2);
      }
    }
  }
  if (among_kinds(parent_kind, {"for_statement", "for_in_statement", "for_range_loop",
                                "for_expression", "while_statement", "while_expression",
                                "do_statement"}) &&
      ts_node_eq(node, child(parent, "body"))) {
    return arm(parent, node, parent_kind == "do_statement" ? "do" : "loop");
  }
  if (among_kinds(node_kind, {"match_arm", "case_clause", "case_statement", "switch_case",
                              "switch_default", "expression_case", "type_case", "default_case",
                              "communication_case"})) {
    const auto control =
        among_kinds(parent_kind, {"block", "compound_statement", "match_block", "switch_body"})
            ? grandparent
            : parent;
    if (among(control,
              {"match_expression", "match_statement", "switch_statement",
               "expression_switch_statement", "type_switch_statement", "select_statement"})) {
      const auto label = among_kinds(node_kind, {"switch_default", "default_case"}) ||
                                 kind(ts_node_child(node, 0)) == "default"
                             ? "default"
                             : "case";
      return arm(control, node, label);
    }
  }
  return std::nullopt;
}

inline BranchPath branches(TSNode node, const std::vector<TSNode> &ancestors,
                           std::size_t ancestor_count) {
  BranchPath path;
  for (std::size_t index = 1; index <= ancestor_count; ++index) {
    const auto parent = ancestors[index - 1];
    const auto next = index == ancestor_count ? node : ancestors[index];
    if (auto branch = branch_arm(parent, next, index < 2 ? TSNode{} : ancestors[index - 2])) {
      path.push_back(std::move(*branch));
    }
  }
  return path;
}

inline BranchPath branches(TSNode node, const std::vector<TSNode> &ancestors) {
  return branches(node, ancestors, ancestors.size());
}

// A narrowed return expression can contribute additional branch arms below
// its containing statement (for example, the two values of a ternary).
inline BranchPath branches_below(TSNode root, TSNode node, const std::vector<TSNode> &ancestors) {
  auto count = ancestors.size();
  // A Rust let condition binds inside the sibling consequence or loop body.
  while (count != 0 && (ts_node_start_byte(node) < ts_node_start_byte(root) ||
                        ts_node_end_byte(node) > ts_node_end_byte(root))) {
    root = ancestors[--count];
  }
  auto path = branches(root, ancestors, count);
  auto previous = count == 0 ? TSNode{} : ancestors[count - 1];
  while (!ts_node_eq(root, node)) {
    const auto next = ts_node_child_with_descendant(root, node);
    if (ts_node_is_null(next)) {
      break;
    }
    if (auto branch = branch_arm(root, next, previous)) {
      path.push_back(std::move(*branch));
    }
    previous = root;
    root = next;
  }
  return path;
}

} // namespace lifecycle_syntax
} // namespace sq
