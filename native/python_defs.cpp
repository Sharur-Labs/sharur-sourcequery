#include "syntax.hpp"

#include <utility>

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

TSNode first_expression(TSNode node) {
  if (!ts_node_is_null(node)) {
    syntax::Cursor cursor(node);
    for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
      if (ts_node_is_named(cursor.node()) && !ts_node_is_extra(cursor.node())) {
        return cursor.node();
      }
    }
  }
  return {};
}

TSNode dependency(TSNode call, std::string_view source) {
  auto target = child(call, "function");
  if (kind(target) == "attribute") {
    target = child(target, "attribute");
  }
  if (kind(target) != "identifier" || text(source, target) != "Depends") {
    return {};
  }
  const auto args = child(call, "arguments");
  if (kind(args) != "argument_list") {
    return {};
  }
  syntax::Cursor cursor(args);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    const auto arg = cursor.node();
    if (!ts_node_is_named(arg) || ts_node_is_extra(arg)) {
      continue;
    }
    if (kind(arg) == "keyword_argument") {
      const auto key = child(arg, "name");
      if (!ts_node_is_null(key) && text(source, key) == "dependency") {
        return child(arg, "value");
      }
    } else if (!among(arg, {"list_splat", "dictionary_splat"})) {
      return arg;
    }
  }
  return {};
}

void record_default(SourceFile &file, const Function &function, TSNode param,
                    std::string_view source) {
  const auto name = child(param, "name");
  const auto value = child(param, "value");
  if (ts_node_is_null(name) || ts_node_is_null(value) || ts_node_is_missing(value)) {
    return;
  }
  auto expression = value;
  while (kind(expression) == "parenthesized_expression") {
    expression = first_expression(expression);
  }
  bool mutable_value = among(expression, {"list", "dictionary", "set"});
  TSNode callable{};
  if (kind(expression) == "call") {
    const auto target = child(expression, "function");
    const auto args = child(expression, "arguments");
    mutable_value = kind(target) == "identifier" && text(source, target) == "set" &&
                    kind(args) == "argument_list" && ts_node_is_null(first_expression(args));
    callable = dependency(expression, source);
  }
  if (ts_node_is_null(callable)) {
    fact(file, "python_defaults", value,
         {text(source, name), text(source, value), int(mutable_value), nullptr}, &function);
  } else {
    fact(file, "python_defaults", value,
         {text(source, name), text(source, value), int(mutable_value), text(source, callable)},
         &function);
  }
}
} // namespace

void python_defs(SourceFile &file, TSNode root, std::string_view source) {
  // extract_script emits definitions in source order, including duplicate names.
  auto function = file.functions.begin();
  syntax::walk(root, [&](TSNode node, const std::vector<TSNode> &ancestors) {
    if (!among(node, {"function_definition", "lambda"}) || function == file.functions.end()) {
      return true;
    }
    auto start = node;
    if (kind(node) == "lambda") {
      // Assigned lambdas are indexed at the binding, not the lambda keyword.
      auto it = ancestors.rbegin();
      while (it != ancestors.rend() && kind(*it) == "parenthesized_expression") {
        ++it;
      }
      if (it == ancestors.rend() || !among(*it, {"assignment", "pair"})) {
        return true;
      }
      start = *it;
    }
    const auto point = ts_node_start_point(start);
    const auto position = std::pair{int(point.row) + 1, int(point.column) + 1};
    while (function != file.functions.end() &&
           std::pair{function->line, function->column} < position) {
      ++function;
    }
    if (function == file.functions.end() ||
        std::pair{function->line, function->column} != position) {
      return true;
    }
    const auto parent = syntax::parent(ancestors);
    if (kind(parent) == "decorated_definition") {
      syntax::Cursor cursor(parent);
      for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
        if (kind(cursor.node()) == "decorator") {
          fact(file, "python_decorators", cursor.node(), {text(source, cursor.node())}, &*function);
        }
      }
    }
    const auto params = child(node, "parameters");
    if (!ts_node_is_null(params)) {
      syntax::Cursor cursor(params);
      for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
        if (among(cursor.node(), {"default_parameter", "typed_default_parameter"})) {
          record_default(file, *function, cursor.node(), source);
        }
      }
    }
    ++function;
    return true;
  });
}
} // namespace sq
