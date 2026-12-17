#include "syntax.hpp"

#include <unordered_map>

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::among_kinds;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

TSNode first(TSNode node) {
  if (!ts_node_is_null(node)) {
    syntax::Cursor cursor(node);
    for (bool more = cursor.first_child(); more; more = cursor.next_sibling()) {
      if (ts_node_is_named(cursor.node()) && !ts_node_is_extra(cursor.node()))
        return cursor.node();
    }
  }
  return {};
}

std::string_view return_kind(TSNode declaration, std::string_view source) {
  auto declarator = child(declaration, "declarator");
  if (kind(declarator) == "function_declarator") {
    syntax::Cursor cursor(declarator);
    for (bool more = cursor.first_child(); more; more = cursor.next_sibling()) {
      if (kind(cursor.node()) == "trailing_return_type") {
        declaration = first(cursor.node());
        declarator = child(declaration, "declarator");
        break;
      }
    }
  }
  if (among(declarator, {"pointer_declarator", "abstract_pointer_declarator"}))
    return "pointer";
  if (among(declarator, {"reference_declarator", "abstract_reference_declarator"}))
    return "reference";
  auto type = child(declaration, "type");
  if (kind(type) == "qualified_identifier" && ts_node_is_null(child(type, "scope")))
    type = child(type, "name");
  if (text(source, child(type, "scope")) != "std")
    return {};
  auto name = child(type, "name");
  if (kind(name) == "template_type")
    name = child(name, "name");
  const auto spelling = text(source, name);
  return among_kinds(spelling, {"string_view", "span"}) ? spelling : std::string_view{};
}

enum class Type { unknown, pointer, signed_int, unsigned_int };

Type declared_type(TSNode type, std::string_view source) {
  if (kind(type) == "type_descriptor") {
    const auto decl = child(type, "declarator");
    if (!ts_node_is_null(decl))
      return kind(decl) == "abstract_pointer_declarator" ? Type::pointer : Type::unknown;
    type = child(type, "type");
  }
  if (kind(type) == "sized_type_specifier") {
    syntax::Cursor cursor(type);
    for (bool more = cursor.first_child(); more; more = cursor.next_sibling()) {
      if (kind(cursor.node()) == "unsigned")
        return Type::unsigned_int;
      if (text(source, cursor.node()) == "double")
        return Type::unknown;
    }
    return Type::signed_int;
  }
  if (kind(type) == "qualified_identifier" && text(source, child(type, "scope")) == "std")
    type = child(type, "name");
  const auto name = text(source, type);
  if (among_kinds(name, {"int", "short", "long", "signed", "int8_t", "int16_t", "int32_t",
                         "int64_t", "intptr_t", "ptrdiff_t", "ssize_t", "intmax_t"}))
    return Type::signed_int;
  if (among_kinds(name, {"unsigned", "size_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
                         "uintptr_t", "uintmax_t"}))
    return Type::unsigned_int;
  return Type::unknown;
}

struct Cast {
  Type type = Type::unknown;
  TSNode operand{};
};

Cast cast(TSNode node, std::string_view source) {
  if (kind(node) == "cast_expression")
    return {declared_type(child(node, "type"), source), child(node, "value")};
  if (kind(node) == "call_expression") {
    auto target = child(node, "function");
    if (text(source, child(target, "name")) == "static_cast")
      target = first(child(target, "arguments"));
    else if (kind(target) != "primitive_type")
      return {};
    return {declared_type(target, source), first(child(node, "arguments"))};
  }
  return {};
}

struct Binding {
  ByteOffset end;
  Type type;
};
using Bindings = std::unordered_map<std::string_view, std::vector<Binding>>;

// Keep unknown declarations too, to shadow a same-named pointer or integer.
void declare(Bindings &bindings, TSNode node, const std::vector<TSNode> &ancestors,
             std::string_view source) {
  const bool parameter = kind(node) != "declaration";
  ByteOffset end = ts_node_end_byte(ancestors.front());
  for (auto it = ancestors.rbegin(); it != ancestors.rend(); ++it) {
    if (parameter && kind(*it) == "declaration")
      return; // Prototype parameters have no surrounding body.
    if (among(*it, {"function_definition", "lambda_expression", "compound_statement",
                    "for_statement", "if_statement", "switch_statement", "declaration_list"})) {
      end = ts_node_end_byte(*it);
      break;
    }
  }
  const auto base = declared_type(child(node, "type"), source);
  syntax::Cursor cursor(node);
  for (bool more = cursor.first_child(); more; more = cursor.next_sibling()) {
    if (cursor.field_name() != "declarator")
      continue;
    auto decl = cursor.node();
    auto type = base;
    while (among(decl, {"init_declarator", "pointer_declarator", "array_declarator",
                        "reference_declarator"})) {
      if (among(decl, {"pointer_declarator", "array_declarator"}))
        type = Type::pointer;
      decl = kind(decl) == "reference_declarator" ? first(decl) : child(decl, "declarator");
    }
    if (kind(decl) == "identifier")
      bindings[text(source, decl)].push_back({end, type});
  }
}

Type operand_type(Bindings &bindings, TSNode node, std::string_view source) {
  while (kind(node) == "parenthesized_expression")
    node = first(node);
  if (kind(node) == "identifier") {
    auto &stack = bindings[text(source, node)];
    while (!stack.empty() && stack.back().end <= ts_node_start_byte(node))
      stack.pop_back();
    return stack.empty() ? Type::unknown : stack.back().type;
  }
  if (kind(node) == "pointer_expression" && kind(child(node, "operator")) == "&")
    return Type::pointer;
  if (kind(node) == "number_literal") {
    const auto literal = text(source, node);
    if (literal.find_first_of(".pP_") != std::string_view::npos ||
        (literal.find_first_of("eE") != std::string_view::npos &&
         literal.find_first_of("xX") == std::string_view::npos))
      return Type::unknown;
    return literal.find_first_of("uU") != std::string_view::npos ? Type::unsigned_int
                                                                : Type::signed_int;
  }
  return cast(node, source).type;
}
} // namespace

void cpp_tags(SourceFile &file, TSNode root, std::string_view source) {
  Bindings bindings;
  auto function = file.functions.begin();
  syntax::walk(root, [&](TSNode node, const std::vector<TSNode> &ancestors) {
    const auto type = kind(node);
    if (type == "function_definition") {
      const auto point = ts_node_start_point(node);
      const auto start = std::pair{int(point.row) + 1, int(point.column) + 1};
      while (function != file.functions.end() && std::pair{function->line, function->column} < start)
        ++function;
      if (function != file.functions.end() && std::pair{function->line, function->column} == start)
        function->return_kind = return_kind(node, source);
    } else if (!ancestors.empty() &&
               among_kinds(type, {"declaration", "parameter_declaration", "optional_parameter_declaration"})) {
      declare(bindings, node, ancestors, source);
    } else if (type == "binary_expression") {
      const auto op = kind(child(node, "operator"));
      if (op == "+" || op == "-") {
        const bool left = operand_type(bindings, child(node, "left"), source) == Type::pointer;
        const bool right = operand_type(bindings, child(node, "right"), source) == Type::pointer;
        if (left || (op == "+" && right))
          fact(file, "expressions", node, {"pointer_arithmetic", text(source, node)});
      }
    } else if (among_kinds(type, {"cast_expression", "call_expression"})) {
      const auto target = cast(node, source);
      if (target.type == Type::unsigned_int || target.type == Type::signed_int) {
        const auto from = operand_type(bindings, target.operand, source);
        if (from == Type::signed_int && target.type == Type::unsigned_int)
          fact(file, "expressions", node, {"signed_to_unsigned", text(source, node)});
        if (from == Type::unsigned_int && target.type == Type::signed_int)
          fact(file, "expressions", node, {"unsigned_to_signed", text(source, node)});
      }
    }
    return true;
  });
}
} // namespace sq
