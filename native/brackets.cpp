#include "syntax.hpp"

#include <unordered_map>

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

TSNode expression(TSNode node) {
  while (among(node, {"parenthesized_expression", "as_expression", "satisfies_expression",
                      "non_null_expression", "type_assertion"})) {
    const bool assertion = kind(node) == "type_assertion";
    const auto count = ts_node_named_child_count(node);
    TSNode value{};
    for (uint32_t i = 0; i < count; ++i) {
      const auto part = ts_node_named_child(node, assertion ? count - i - 1 : i);
      if (!ts_node_is_extra(part)) {
        value = part;
        break;
      }
    }
    node = value;
  }
  return node;
}

bool literal_key(TSNode key) {
  key = expression(key);
  if (kind(key) != "template_string")
    return among(key, {"string", "number", "null", "false", "true", "regex"});
  syntax::Cursor cursor(key);
  for (bool more = cursor.first_child(); more; more = cursor.next_sibling()) {
    if (kind(cursor.node()) == "template_substitution")
      return false;
  }
  return true;
}

bool function_scope(TSNode node) {
  return among(node, {"program", "arrow_function", "function_declaration", "function_expression",
                      "generator_function", "generator_function_declaration", "method_definition"});
}

ByteOffset scope_end(const std::vector<TSNode> &ancestors, bool lexical) {
  for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
    if (function_scope(*it) ||
        (lexical && among(*it, {"statement_block", "for_statement", "for_in_statement",
                                "switch_body"})))
      return ts_node_end_byte(*it);
  }
  return 0;
}

struct Binding {
  ByteOffset end;
  std::string_view factory;
};
struct Write {
  ByteOffset after;
  std::string_view name;
  Binding binding;
  bool update;
};

} // namespace

void brackets(SourceFile &file, TSNode root, std::string_view source) {
  if (source.find('[') == std::string_view::npos)
    return;

  // Only associate syntactic calls, never infer a runtime type from a name.
  auto factory = [&](TSNode value) {
    value = expression(value);
    return among(value, {"new_expression", "call_expression"}) ? text(source, value)
                                                              : std::string_view{};
  };
  std::unordered_map<std::string_view, std::vector<Binding>> bindings;
  std::vector<Write> pending;
  auto active = [&](std::string_view name, ByteOffset offset) -> std::vector<Binding> & {
    auto &stack = bindings[name];
    while (!stack.empty() && stack.back().end <= offset)
      stack.pop_back();
    return stack;
  };

  syntax::walk(root, [&](TSNode node, const std::vector<TSNode> &ancestors) {
    const auto offset = ts_node_start_byte(node);
    // A read in the RHS of a reassignment still sees the previous initializer.
    while (!pending.empty() && pending.back().after <= offset) {
      auto write = pending.back();
      pending.pop_back();
      auto &stack = active(write.name, offset);
      if (write.update && !stack.empty())
        write.binding.end = std::min(write.binding.end, stack.back().end);
      if (!stack.empty() && stack.back().end == write.binding.end)
        stack.pop_back();
      stack.push_back(write.binding);
    }

    const auto type = kind(node);
    if (type == "subscript_expression") {
      const auto object = child(node, "object");
      const auto key = child(node, "index");
      if (ts_node_is_null(object) || ts_node_is_null(key) || ts_node_is_missing(key))
        return true;
      const auto base = expression(object);
      auto call = factory(base);
      if (kind(base) == "identifier") {
        const auto &stack = active(text(source, base), offset);
        if (!stack.empty())
          call = stack.back().factory;
      }
      fact(file, "bracket_sites", node,
           {text(source, object), text(source, key), static_cast<int>(!literal_key(key)),
            call.empty() ? FactValue(nullptr) : FactValue(call)});
      return true;
    }

    TSNode target{}, value{};
    ByteOffset end = 0;
    bool update = false;
    auto after = ts_node_end_byte(node);
    if (type == "variable_declarator") {
      target = child(node, "name");
      value = child(node, "value");
      end = scope_end(ancestors, kind(syntax::parent(ancestors)) == "lexical_declaration");
    } else if (among(node, {"assignment_expression", "augmented_assignment_expression",
                            "update_expression"})) {
      target = child(node, type == "update_expression" ? "argument" : "left");
      if (type == "assignment_expression")
        value = child(node, "right");
      end = scope_end(ancestors, false);
      update = true;
    } else if (type == "catch_clause" || type == "for_in_statement" || function_scope(node)) {
      target = child(node, type == "for_in_statement" ? "left" : "parameter");
      if (ts_node_is_null(target))
        target = child(node, "parameters");
      end = after;
      after = offset;
    } else {
      return true;
    }
    if (ts_node_is_null(target))
      return true;

    // Destructuring shadows names without identifying the factory of each part.
    syntax::walk(target, [&](TSNode part, const std::vector<TSNode> &path) {
      const auto parent = syntax::parent(path);
      if ((among(parent, {"assignment_pattern", "object_assignment_pattern"}) &&
           !ts_node_eq(part, child(parent, "left"))) ||
          (kind(parent) == "pair_pattern" && !ts_node_eq(part, child(parent, "value"))) ||
          (among(parent, {"required_parameter", "optional_parameter"}) &&
           ts_node_eq(part, child(parent, "value"))))
        return false;
      if (among(part, {"identifier", "shorthand_property_identifier_pattern"})) {
        const auto call = ts_node_eq(target, part) ? factory(value) : std::string_view{};
        pending.push_back({after, text(source, part), {end, call}, update});
      }
      return among(part, {"formal_parameters", "array_pattern", "object_pattern", "rest_pattern",
                          "required_parameter", "optional_parameter", "pair_pattern",
                          "assignment_pattern", "object_assignment_pattern"});
    });
    return true;
  });
}
} // namespace sq
