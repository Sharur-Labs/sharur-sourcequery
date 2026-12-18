#include "syntax.hpp"

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

bool type_declaration(TSNode node) {
  return among(node, {"class_declaration", "interface_declaration", "enum_declaration",
                      "record_declaration", "annotation_type_declaration", "struct_declaration"});
}

// Both extractors visit definitions in source order. Match the declaration's
// start, including modifiers, so overloads and same-line methods stay distinct.
const Function *method_at(const SourceFile &file, TSNode declaration) {
  const auto point = ts_node_start_point(declaration);
  const std::pair<int, int> start{point.row + 1, point.column + 1};
  const auto found = std::lower_bound(file.functions.begin(), file.functions.end(), start,
                                      [](const Function &fn, auto pos) {
                                        return std::pair{fn.line, fn.column} < pos;
                                      });
  return found != file.functions.end() && std::pair{found->line, found->column} == start
             ? &*found
             : nullptr;
}

TSNode argument_list(TSNode node) {
  if (kind(node) != "attribute") {
    return child(node, "arguments");
  }
  for (uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
    const auto item = ts_node_named_child(node, i);
    if (kind(item) == "attribute_argument_list") {
      return item;
    }
  }
  return {};
}

// A C# [return: ...] list applies to the result, not the method itself.
bool declaration_target(TSNode list) {
  for (uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
    const auto item = ts_node_named_child(list, i);
    if (!ts_node_is_extra(item)) {
      return kind(item) != "attribute_target_specifier" ||
             among(ts_node_child(item, 0), {"type", "method"});
    }
  }
  return false;
}
} // namespace

void annotations(SourceFile &file, TSNode root, std::string_view source) {
  std::string prefix = file.package;
  syntax::walk(root, [&](TSNode node, const std::vector<TSNode> &ancestors) {
    if (kind(node) == "file_scoped_namespace_declaration") {
      prefix = text(source, child(node, "name"));
      return false;
    }
    if (!among(node, {"annotation", "marker_annotation", "attribute"})) {
      return true;
    }
    // Only direct declaration annotations count. In particular, ignore
    // parameter annotations and nested annotations inside argument lists.
    auto owner = ancestors.rbegin();
    if (owner == ancestors.rend() || !among(*owner, {"modifiers", "attribute_list"}) ||
        (kind(*owner) == "attribute_list" && !declaration_target(*owner))) {
      return false;
    }
    ++owner;
    while (owner != ancestors.rend() &&
           among(*owner, {"preproc_if_in_attribute_list", "preproc_elif", "preproc_else"})) {
      ++owner;
    }
    if (owner == ancestors.rend()) {
      return false;
    }
    const auto declaration = *owner;
    const bool method = among(declaration, {"method_declaration", "constructor_declaration",
                                            "compact_constructor_declaration"});
    if (!method && !type_declaration(declaration)) {
      return false;
    }
    std::string enclosing = prefix;
    bool has_type = false;
    for (const auto ancestor : ancestors) {
      if (among(ancestor, {"object_creation_expression", "enum_constant"})) {
        // An anonymous Java class has no named type to link to.
        return false;
      }
      if (type_declaration(ancestor) || kind(ancestor) == "namespace_declaration") {
        has_type |= type_declaration(ancestor);
        if (!enclosing.empty()) {
          enclosing += '.';
        }
        enclosing += text(source, child(ancestor, "name"));
      }
    }
    if (!has_type) {
      return false;
    }
    const auto args = argument_list(node);
    // Bodyless C# methods have no functions row. Keep their name for lookup.
    fact(file, "annotations", node,
         {enclosing, method ? "method" : "class",
          method ? FactValue(text(source, child(declaration, "name"))) : FactValue(nullptr),
          text(source, child(node, "name")),
          ts_node_is_null(args) ? FactValue(nullptr) : FactValue(text(source, args))},
         method ? method_at(file, declaration) : nullptr);
    return false;
  });
}
} // namespace sq
