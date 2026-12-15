#include "extract.hpp"
#include "uses.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sq {
namespace {

bool present(TSNode node) { return !ts_node_is_null(node); }

std::string_view type(TSNode node) {
  return present(node) ? std::string_view(ts_node_type(node)) : std::string_view{};
}

bool is(TSNode node, std::initializer_list<std::string_view> candidates) {
  return std::find(candidates.begin(), candidates.end(), type(node)) != candidates.end();
}

TSNode field(TSNode node, std::string_view name) {
  return present(node)
             ? ts_node_child_by_field_name(node, name.data(), static_cast<uint32_t>(name.size()))
             : TSNode{};
}

class Cursor {
public:
  explicit Cursor(TSNode node) : cursor_(ts_tree_cursor_new(node)) {}
  ~Cursor() { ts_tree_cursor_delete(&cursor_); }
  Cursor(const Cursor &) = delete;
  Cursor &operator=(const Cursor &) = delete;
  Cursor(Cursor &&) = delete;
  Cursor &operator=(Cursor &&) = delete;

  bool first_child() { return ts_tree_cursor_goto_first_child(&cursor_); }
  bool next_sibling() { return ts_tree_cursor_goto_next_sibling(&cursor_); }
  [[nodiscard]] TSNode node() const { return ts_tree_cursor_current_node(&cursor_); }
  [[nodiscard]] std::string_view field_name() const {
    const auto *name = ts_tree_cursor_current_field_name(&cursor_);
    return name != nullptr ? std::string_view(name) : std::string_view{};
  }

private:
  TSTreeCursor cursor_;
};

std::vector<TSNode> named_children(TSNode node) {
  std::vector<TSNode> children;
  if (!present(node)) {
    return children;
  }
  Cursor cursor(node);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    if (ts_node_is_named(cursor.node())) {
      children.push_back(cursor.node());
    }
  }
  return children;
}

TSNode first_child(TSNode node) {
  for (const auto child : named_children(node)) {
    if (type(child) != "comment") {
      return child;
    }
  }
  return {};
}

TSNode unparenthesize(TSNode node) {
  while (type(node) == "parenthesized_expression") {
    const auto child = first_child(node);
    if (!present(child)) {
      break;
    }
    node = child;
  }
  return node;
}

bool token(TSNode node, std::string_view value) {
  Cursor cursor(node);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    if (!ts_node_is_named(cursor.node()) && type(cursor.node()) == value) {
      return true;
    }
  }
  return false;
}

// Explicit reverse insertion keeps syntax records ordered by source position.
void append_children(std::vector<TSNode> &pending, TSNode parent) {
  const auto children = named_children(parent);
  pending.insert(pending.end(), children.rbegin(), children.rend());
}

class ScriptSyntax {
public:
  ScriptSyntax(std::string_view source, bool python) : source_(source), python_(python) {}

  [[nodiscard]] std::string text(TSNode node) const {
    const auto begin = ts_node_start_byte(node);
    return std::string(source_.substr(begin, ts_node_end_byte(node) - begin));
  }

  [[nodiscard]] bool function_node(TSNode node) const {
    return python_ ? is(node, {"function_definition", "lambda"})
                   : is(node, {"arrow_function", "function_declaration", "function_expression",
                               "generator_function", "generator_function_declaration",
                               "method_definition"});
  }

  [[nodiscard]] bool nested_scope(TSNode node) const {
    return function_node(node) || is(node, {"class", "class_definition", "class_declaration",
                                            "abstract_class_declaration"});
  }

  [[nodiscard]] bool is_call(TSNode node) const {
    return python_ ? type(node) == "call" : is(node, {"call_expression", "new_expression"});
  }

  [[nodiscard]] std::optional<std::pair<std::string, TSNode>> definition(TSNode node) const {
    if (is(node, {"lambda", "arrow_function", "function_expression", "generator_function"})) {
      auto wrapper = node;
      auto parent = ts_node_parent(wrapper);
      while (type(parent) == "parenthesized_expression") {
        wrapper = parent;
        parent = ts_node_parent(wrapper);
      }
      if (const auto binding = function_binding(parent, wrapper)) {
        return binding;
      }
    }
    const auto name = field(node, "name");
    if (present(name) && !ts_node_is_missing(name)) {
      return std::pair{property_name(name), node};
    }
    return std::nullopt;
  }

  [[nodiscard]] std::string property_name(TSNode node) const {
    if (type(node) == "computed_property_name") {
      const auto child = first_child(node);
      if (is(child, {"string", "number"})) {
        node = child;
      }
    }
    const auto value = text(node);
    return type(node) == "string" && value.size() >= 2 ? value.substr(1, value.size() - 2) : value;
  }

  static TSNode parameter_binding(TSNode node) {
    while (present(node) && !is(node, {"identifier", "this"})) {
      if (is(node, {"typed_default_parameter", "default_parameter"})) {
        node = field(node, "name");
      } else if (is(node, {"required_parameter", "optional_parameter"})) {
        node = field(node, "pattern");
      } else if (type(node) == "assignment_pattern") {
        node = field(node, "left");
      } else if (is(node, {"typed_parameter", "rest_pattern", "list_splat_pattern",
                           "dictionary_splat_pattern"})) {
        node = first_child(node);
      } else {
        return {};
      }
    }
    return node;
  }

  [[nodiscard]] std::vector<std::string> bindings(TSNode target) const {
    std::vector<std::string> names;
    std::vector<TSNode> pending{target};
    while (!pending.empty()) {
      const auto node = unparenthesize(pending.back());
      pending.pop_back();
      if (is(node, {"identifier", "shorthand_property_identifier_pattern"}) &&
          !ts_node_is_missing(node)) {
        names.push_back(text(node));
      } else if (is(node, {"list_pattern", "tuple_pattern", "pattern_list", "expression_list",
                           "array_pattern", "object_pattern", "rest_pattern", "as_pattern_target",
                           "list_splat_pattern"})) {
        append_children(pending, node);
      } else if (type(node) == "pair_pattern") {
        pending.push_back(field(node, "value"));
      } else if (is(node, {"assignment_pattern", "object_assignment_pattern"})) {
        pending.push_back(field(node, "left"));
      }
    }
    return names;
  }

  [[nodiscard]] std::vector<std::string> comprehension_bindings(TSNode node) const {
    std::vector<std::string> names;
    auto parent = ts_node_parent(node);
    while (present(parent) && !nested_scope(parent)) {
      if (comprehension(parent)) {
        // Earlier clauses are visible to later clauses. The body runs last.
        const auto in_body = ts_node_eq(node, field(parent, "body"));
        for (const auto clause : named_children(parent)) {
          if (!in_body && ts_node_eq(clause, node)) {
            break;
          }
          if (type(clause) == "for_in_clause") {
            const auto bound = bindings(field(clause, "left"));
            names.insert(names.end(), bound.begin(), bound.end());
          }
        }
      }
      node = parent;
      parent = ts_node_parent(parent);
    }
    return names;
  }

  [[nodiscard]] std::vector<std::string> identifiers(TSNode expression, TSNode owner) const {
    std::vector<std::string> names;
    std::vector<TSNode> pending{expression};
    while (!pending.empty()) {
      const auto node = pending.back();
      pending.pop_back();
      if (!present(node) || nested_scope(node) || is_call(node) || comprehension(node)) {
        continue;
      }
      if (is(node, {"identifier", "shorthand_property_identifier"})) {
        auto name = text(node);
        if (std::find(names.begin(), names.end(), name) == names.end()) {
          names.push_back(std::move(name));
        }
      } else if (is(node, {"attribute", "member_expression"})) {
        pending.push_back(field(node, "object"));
      } else if (is(node, {"keyword_argument", "named_expression"})) {
        pending.push_back(field(node, "value"));
      } else if (is(node, {"assignment", "assignment_expression"})) {
        pending.push_back(field(node, "right"));
      } else if (is(node, {"as_expression", "satisfies_expression"})) {
        pending.push_back(first_child(node));
      } else if (is(node, {"jsx_opening_element", "jsx_self_closing_element"})) {
        const auto children = named_children(node);
        for (auto child = children.rbegin(); child != children.rend(); ++child) {
          if (is(*child, {"jsx_attribute", "jsx_expression"})) {
            pending.push_back(*child);
          }
        }
      } else if (!is(node, {"jsx_closing_element", "type", "type_annotation", "type_arguments"})) {
        append_children(pending, node);
      }
    }
    if (python_ && !names.empty()) {
      const auto shadowed = comprehension_bindings(owner);
      names.erase(std::remove_if(names.begin(), names.end(),
                                 [&](const auto &name) {
                                   return std::find(shadowed.begin(), shadowed.end(), name) !=
                                          shadowed.end();
                                 }),
                  names.end());
    }
    return names;
  }

  [[nodiscard]] bool python() const { return python_; }
  [[nodiscard]] std::string_view source() const { return source_; }

private:
  static bool comprehension(TSNode node) {
    return is(node, {"list_comprehension", "dictionary_comprehension", "set_comprehension",
                     "generator_expression"});
  }

  [[nodiscard]] std::optional<std::pair<std::string, TSNode>>
  function_binding(TSNode parent, TSNode expression) const {
    std::string_view name_field = "name";
    std::string_view value_field = "value";
    if (is(parent, {"assignment", "assignment_expression"})) {
      name_field = "left";
      value_field = "right";
    } else if (type(parent) == "field_definition") {
      name_field = "property";
    } else if (type(parent) == "pair") {
      name_field = "key";
    } else if (type(parent) == "export_statement") {
      if (!present(field(expression, "name")) && token(parent, "default")) {
        return std::pair{std::string("default"), parent};
      }
      return std::nullopt;
    } else if (!is(parent, {"variable_declarator", "public_field_definition"})) {
      return std::nullopt;
    }

    auto target = field(parent, name_field);
    if (is(target, {"attribute", "member_expression"})) {
      target = field(target, python_ ? "attribute" : "property");
    }
    if (ts_node_eq(field(parent, value_field), expression) &&
        is(target, {"identifier", "property_identifier", "private_property_identifier", "string",
                    "number", "computed_property_name"})) {
      return std::pair{property_name(target), parent};
    }
    return std::nullopt;
  }

  std::string_view source_;
  bool python_;
};
int line(TSNode node) { return static_cast<int>(ts_node_start_point(node).row) + 1; }
int column(TSNode node) { return static_cast<int>(ts_node_start_point(node).column) + 1; }

std::optional<CallSite> result_call(TSNode value, const ScriptSyntax &syntax) {
  value = unparenthesize(value);
  if (!syntax.is_call(value) || ts_node_has_error(value)) {
    return std::nullopt;
  }
  return CallSite{ts_node_start_byte(value), ts_node_end_byte(value)};
}

ReturnValue return_value(TSNode node, TSNode value, const ScriptSyntax &syntax) {
  const auto offset = present(value) ? ts_node_start_byte(value) : ts_node_end_byte(node);
  return {line(node),
          column(node),
          offset,
          syntax.identifiers(value, node),
          result_call(value, syntax),
          lifecycle_syntax::branches(present(value) ? value : node),
          ts_node_end_byte(present(value) ? value : node)};
}

void append_returns(Function &function, TSNode node, TSNode value, const ScriptSyntax &syntax) {
  lifecycle_syntax::returned_expressions(value, [&](TSNode expression) {
    function.returns.push_back(return_value(node, expression, syntax));
  });
}

std::string parameter_kind(TSNode syntax, bool positional_only, bool keyword_only) {
  if (type(syntax) == "typed_parameter") {
    syntax = first_child(syntax);
  } else if (is(syntax, {"required_parameter", "optional_parameter"})) {
    syntax = field(syntax, "pattern");
  }
  if (is(syntax, {"list_splat_pattern", "rest_pattern"})) {
    return "variadic_positional";
  }
  if (type(syntax) == "dictionary_splat_pattern") {
    return "variadic_keyword";
  }
  if (positional_only) {
    return "positional_only";
  }
  return keyword_only ? "keyword_only" : "positional";
}

void parameters(Function &function, std::unordered_set<std::string> &locals, TSNode node,
                const ScriptSyntax &syntax) {
  const auto formal = field(node, "parameters");
  if (!present(formal)) {
    const auto single = field(node, "parameter");
    if (present(single) && !ts_node_is_missing(single)) {
      function.parameters.push_back({syntax.text(single), 1, line(single), column(single)});
      locals.insert(function.parameters.back().name);
    }
    return;
  }
  const auto children = named_children(formal);
  bool positional_only = std::any_of(children.begin(), children.end(), [](auto child) {
    return type(child) == "positional_separator";
  });
  bool keyword_only = false;
  int position = 0;
  for (const auto child : children) {
    if (type(child) == "positional_separator") {
      positional_only = false;
      continue;
    }
    if (type(child) == "keyword_separator") {
      keyword_only = true;
      continue;
    }
    if (type(child) == "comment") {
      continue;
    }
    const auto name = ScriptSyntax::parameter_binding(child);
    if (type(name) == "this") {
      continue;
    }
    ++position;
    auto kind = parameter_kind(child, positional_only, keyword_only);
    if (type(name) == "identifier" && !ts_node_is_missing(name)) {
      function.parameters.push_back({syntax.text(name), position, line(name), column(name), kind});
      locals.insert(function.parameters.back().name);
    } else {
      auto pattern = child;
      if (is(child, {"required_parameter", "optional_parameter"})) {
        pattern = field(child, "pattern");
      }
      const auto names = syntax.bindings(pattern);
      locals.insert(names.begin(), names.end());
    }
    if (syntax.python() && kind == "variadic_positional") {
      keyword_only = true;
    }
  }
}

std::optional<std::string> call_head(TSNode callee, const ScriptSyntax &syntax) {
  while (is(callee, {"attribute", "member_expression"})) {
    const auto name = field(callee, syntax.python() ? "attribute" : "property");
    if (present(field(callee, "optional_chain")) ||
        !is(name, {"identifier", "property_identifier"})) {
      return std::nullopt;
    }
    callee = field(callee, "object");
  }
  if (type(callee) != "identifier") {
    return std::nullopt;
  }
  return syntax.text(callee);
}

std::optional<Call> make_call(TSNode node, const ScriptSyntax &syntax) {
  const bool constructor = type(node) == "new_expression";
  const auto callee = field(node, constructor ? "constructor" : "function");
  if (!present(callee) || ts_node_is_missing(callee)) {
    return std::nullopt;
  }
  Call result{syntax.text(callee), line(node), column(node), {}};
  result.offset = ts_node_start_byte(node);
  result.end_offset = ts_node_end_byte(node);
  result.branches = lifecycle_syntax::branches(node);
  const auto arguments = field(node, "arguments");
  result.supported = !constructor && !ts_node_has_error(node) &&
                     type(arguments) != "template_string" && call_head(callee, syntax).has_value();
  if (!present(arguments)) {
    return result;
  }
  const auto values = is(arguments, {"argument_list", "arguments"})
                          ? named_children(arguments)
                          : std::vector<TSNode>{arguments};
  for (const auto child : values) {
    if (type(child) == "comment" || ts_node_is_missing(child)) {
      continue;
    }
    Argument argument{syntax.text(child),
                      static_cast<int>(result.arguments.size()) + 1,
                      line(child),
                      column(child),
                      ts_node_start_byte(child),
                      syntax.identifiers(child, node),
                      "positional",
                      {}};
    if (type(child) == "keyword_argument") {
      argument.kind = "keyword";
      const auto name = field(child, "name");
      if (present(name)) {
        argument.keyword = syntax.text(name);
      }
    } else if (is(child, {"list_splat", "spread_element"})) {
      argument.kind = "variadic_positional";
    } else if (type(child) == "dictionary_splat") {
      argument.kind = "variadic_keyword";
    }
    result.arguments.push_back(std::move(argument));
  }
  return result;
}

TSNode assignment_target(TSNode node) {
  if (type(node) == "variable_declarator" || type(node) == "named_expression") {
    return field(node, "name");
  }
  if (type(node) == "update_expression") {
    return field(node, "argument");
  }
  if (is(node, {"assignment", "augmented_assignment", "assignment_expression",
                "augmented_assignment_expression"})) {
    return field(node, "left");
  }
  if (is(node, {"delete_statement", "as_pattern_target"})) {
    return first_child(node);
  }
  return {};
}

TSNode javascript_lexical_scope(TSNode node) {
  auto scope = ts_node_parent(node);
  while (present(scope) &&
         !is(scope, {"statement_block", "for_statement", "for_in_statement", "switch_body"})) {
    scope = ts_node_parent(scope);
  }
  return scope;
}

void assignments(std::vector<Assignment> &records, TSNode node, const ScriptSyntax &syntax) {
  const auto target = assignment_target(node);
  if (!present(target) || type(node) == "as_pattern_target") {
    return;
  }
  auto owner = node;
  TSNode value{};
  std::size_t scope_end = 0;
  if (type(node) == "variable_declarator") {
    value = field(node, "value");
    const auto declaration = ts_node_parent(node);
    if (type(declaration) == "lexical_declaration") {
      const auto scope = javascript_lexical_scope(declaration);
      if (present(scope)) {
        scope_end = ts_node_end_byte(scope);
      }
    } else if (!present(value)) {
      return;
    }
  } else if (type(node) == "named_expression") {
    value = field(node, "value");
  } else if (!is(node, {"update_expression", "delete_statement"})) {
    value = field(node, "right");
    if (!present(value)) {
      return;
    }
    while (type(value) == "assignment") {
      value = field(value, "right");
    }
    while (type(ts_node_parent(owner)) == "assignment") {
      owner = ts_node_parent(owner);
    }
  }
  const auto augmented =
      is(node, {"augmented_assignment", "augmented_assignment_expression", "update_expression"});
  const auto simple = type(unparenthesize(target)) == "identifier";
  const auto references = simple ? syntax.identifiers(value, node) : Names{};
  const auto call = simple && !augmented ? result_call(value, syntax) : std::nullopt;
  const auto branches = lifecycle_syntax::branches(node);
  for (auto name : syntax.bindings(target)) {
    auto inputs = references;
    if (augmented && std::find(inputs.begin(), inputs.end(), name) == inputs.end()) {
      inputs.insert(inputs.begin(), name);
    }
    records.push_back({std::move(name), std::move(inputs), ts_node_end_byte(owner), scope_end,
                       line(target), column(target), call, branches});
  }
}

void implicit_bindings(std::vector<Assignment> &records, TSNode node, const ScriptSyntax &syntax) {
  TSNode target{};
  TSNode start{};
  std::size_t scope_end = 0;
  if (type(node) == "for_in_statement" || (syntax.python() && type(node) == "for_statement")) {
    target = field(node, "left");
    start = field(node, "right");
    const auto declaration = field(node, "kind");
    if (is(declaration, {"const", "let"})) {
      start = target;
      scope_end = ts_node_end_byte(node);
    }
  } else if (type(node) == "catch_clause") {
    target = field(node, "parameter");
    start = target;
    scope_end = ts_node_end_byte(node);
  } else if (is(node, {"except_clause", "with_item"})) {
    start = field(node, "value");
    if (type(start) == "as_pattern") {
      target = field(start, "alias");
    }
  } else if (is(node, {"function_definition", "class_definition"})) {
    start = node;
    target = field(node, "name");
  }
  if (present(target) && present(start)) {
    for (auto name : syntax.bindings(target)) {
      records.push_back({std::move(name),
                         {},
                         ts_node_end_byte(start),
                         scope_end,
                         line(target),
                         column(target),
                         std::nullopt,
                         lifecycle_syntax::branches(node)});
    }
  }
}
std::string static_specifier(TSNode statement, const ScriptSyntax &syntax) {
  const auto source = field(statement, "source");
  if (type(source) != "string") {
    return {};
  }
  const auto children = named_children(source);
  if (std::any_of(children.begin(), children.end(),
                  [](auto child) { return type(child) != "string_fragment"; })) {
    return {};
  }
  return syntax.property_name(source);
}

std::string python_module(TSNode node, const ScriptSyntax &syntax) {
  auto module = syntax.text(node);
  module.erase(std::remove_if(module.begin(), module.end(),
                              [](char character) {
                                return character == ' ' || character == '\t' || character == '\r' ||
                                       character == '\n';
                              }),
               module.end());
  return module;
}

std::vector<Import> python_imports(TSNode node, const ScriptSyntax &syntax) {
  std::vector<Import> result;
  const auto module = field(node, "module_name");
  Cursor cursor(node);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    if (cursor.field_name() != "name") {
      continue;
    }
    const auto child = cursor.node();
    const bool aliased = type(child) == "aliased_import";
    const auto name = aliased ? field(child, "name") : child;
    const auto alias = field(child, "alias");
    if (!present(name)) {
      continue;
    }
    const auto imported = python_module(name, syntax);
    const auto head = imported.substr(0, imported.find('.'));
    const auto local = present(alias) ? syntax.text(alias) : head;
    if (present(module)) {
      result.push_back({local, python_module(module, syntax), imported});
    } else if (!aliased || local != head || imported == head) {
      result.push_back({local, imported, {}});
    }
  }
  return result;
}

std::vector<Import> javascript_imports(TSNode node, const ScriptSyntax &syntax) {
  std::vector<Import> result;
  const auto source = static_specifier(node, syntax);
  if (source.empty() || token(node, "type")) {
    return result;
  }
  for (const auto child : named_children(node)) {
    if (type(child) != "import_clause") {
      continue;
    }
    for (const auto part : named_children(child)) {
      if (type(part) == "identifier") {
        result.push_back({syntax.text(part), source, "default"});
      } else if (type(part) == "namespace_import") {
        const auto local = first_child(part);
        if (present(local)) {
          result.push_back({syntax.text(local), source, {}});
        }
      } else if (type(part) == "named_imports") {
        for (const auto item : named_children(part)) {
          const auto name = field(item, "name");
          const auto alias = field(item, "alias");
          if (present(name) && !token(item, "type")) {
            result.push_back({syntax.property_name(present(alias) ? alias : name), source,
                              syntax.property_name(name)});
          }
        }
      }
    }
  }
  return result;
}

std::vector<Import> imports(TSNode node, const ScriptSyntax &syntax) {
  if (!is(node, {"import_statement", "import_from_statement"}) || ts_node_has_error(node)) {
    return {};
  }
  return syntax.python() ? python_imports(node, syntax) : javascript_imports(node, syntax);
}

TSNode module_statement(TSNode node, TSNode root) {
  while (
      is(ts_node_parent(node), {"decorated_definition", "expression_statement", "export_statement",
                                "lexical_declaration", "variable_declaration"})) {
    node = ts_node_parent(node);
  }
  return ts_node_eq(ts_node_parent(node), root) ? node : TSNode{};
}

bool module_binding(TSNode node, TSNode statement) {
  if (!present(statement) || type(statement) == "decorated_definition") {
    return false;
  }
  if (is(node, {"function_definition", "function_declaration", "generator_function_declaration",
                "variable_declarator", "export_statement"})) {
    return true;
  }
  return type(node) == "assignment" && type(field(node, "left")) == "identifier";
}

std::vector<std::string> binding_names(TSNode node, const ScriptSyntax &syntax) {
  if (is(node, {"function_definition", "function_declaration", "generator_function_declaration",
                "class_definition", "class_declaration", "abstract_class_declaration"})) {
    return syntax.bindings(field(node, "name"));
  }
  const auto target = assignment_target(node);
  if (present(target)) {
    return syntax.bindings(target);
  }
  std::vector<std::string> names;
  for (auto binding : imports(node, syntax)) {
    names.push_back(std::move(binding.local));
  }
  return names;
}

bool script_parameter_read(TSNode node, std::string_view name, bool target,
                           const ScriptSyntax &syntax) {
  const auto reference = node;
  auto parent = ts_node_parent(node);
  if (target) {
    while (type(parent) == "parenthesized_expression") {
      parent = ts_node_parent(parent);
    }
    if (!is(parent, {"augmented_assignment", "augmented_assignment_expression", "update_expression"})) {
      return false;
    }
  }
  for (; present(parent) && !is(parent, {"block", "statement_block"}) &&
         !syntax.nested_scope(parent);
       node = parent, parent = ts_node_parent(parent)) {
    if (ts_node_eq(node, field(parent, "type")) ||
        ts_node_eq(node, field(parent, "type_arguments")) ||
        ts_node_eq(node, field(parent, "attribute")) ||
        is(parent, {"global_statement", "nonlocal_statement", "import_statement",
                    "import_from_statement", "type_annotation", "case_pattern"})) {
      return false;
    }
    if ((is(parent, {"keyword_argument", "named_expression", "variable_declarator"}) &&
         ts_node_eq(node, field(parent, "name"))) ||
        (is(parent, {"for_in_clause", "for_in_statement", "for_statement", "pair_pattern",
                     "assignment_pattern", "object_assignment_pattern"}) &&
         ts_node_eq(node, field(parent, "left"))) ||
        ts_node_eq(node, field(parent, "alias"))) {
      return false;
    }
    if (is(parent, {"jsx_opening_element", "jsx_self_closing_element", "jsx_closing_element"}) &&
        ts_node_eq(node, field(parent, "name"))) {
      return false;
    }
  }
  if (syntax.python()) {
    const auto shadowed = syntax.comprehension_bindings(reference);
    return std::find(shadowed.begin(), shadowed.end(), name) == shadowed.end();
  }
  return true;
}

void javascript_shadows(std::vector<Assignment> &shadows, TSNode node, const ScriptSyntax &syntax) {
  auto target = TSNode{};
  auto scope = TSNode{};
  if (type(node) == "variable_declarator" && type(ts_node_parent(node)) == "lexical_declaration") {
    target = field(node, "name");
    scope = javascript_lexical_scope(ts_node_parent(node));
  } else if (type(node) == "for_in_statement" && is(field(node, "kind"), {"const", "let"})) {
    target = field(node, "left");
    scope = node;
  } else if (is(node, {"class_declaration", "abstract_class_declaration", "function_declaration",
                       "generator_function_declaration"})) {
    target = field(node, "name");
    scope = javascript_lexical_scope(node);
  }
  if (present(scope)) {
    for (auto name : syntax.bindings(target)) {
      shadows.push_back({std::move(name), {}, ts_node_start_byte(scope), ts_node_end_byte(scope)});
    }
  }
}

void collect_function(Function &function, TSNode declaration, TSNode body, bool module_scope,
                      const ScriptSyntax &syntax) {
  std::unordered_set<std::string> local_names;
  parameters(function, local_names, declaration, syntax);
  if (type(declaration) == "arrow_function" && type(body) != "statement_block") {
    append_returns(function, body, body, syntax);
  }
  if (is(declaration, {"function_expression", "generator_function"})) {
    const auto inner = field(declaration, "name");
    if (present(inner)) {
      local_names.insert(syntax.text(inner));
    }
  }
  std::vector<std::string> heads;
  std::vector<TSNode> possible_uses;
  std::vector<Assignment> shadows;
  std::vector<TSNode> pending{body};
  while (!pending.empty()) {
    const auto node = pending.back();
    pending.pop_back();
    const auto locals = binding_names(node, syntax);
    local_names.insert(locals.begin(), locals.end());
    if (!function.parameters.empty() && !syntax.python() &&
        (!locals.empty() || type(node) == "for_in_statement")) {
      javascript_shadows(shadows, node, syntax);
    }
    const auto earlier = function.assignments.size();
    implicit_bindings(function.assignments, node, syntax);
    for (auto index = earlier; index < function.assignments.size(); ++index) {
      local_names.insert(function.assignments[index].name);
    }
    if (syntax.nested_scope(node)) {
      continue;
    }
    if (!function.parameters.empty() && is(node, {"identifier", "shorthand_property_identifier"})) {
      possible_uses.push_back(node);
    }
    if (syntax.is_call(node)) {
      if (auto call = make_call(node, syntax)) {
        auto head = call_head(field(node, "function"), syntax).value_or(std::string{});
        if (call->supported && syntax.python()) {
          const auto shadowed = syntax.comprehension_bindings(node);
          call->supported = std::find(shadowed.begin(), shadowed.end(), head) == shadowed.end();
        }
        heads.push_back(std::move(head));
        function.calls.push_back(std::move(*call));
      }
    } else {
      assignments(function.assignments, node, syntax);
      if (type(node) == "return_statement") {
        append_returns(function, node, first_child(node), syntax);
      }
    }
    append_children(pending, node);
  }
  std::stable_sort(function.assignments.begin(), function.assignments.end(),
                   [](const auto &a, const auto &b) { return a.offset < b.offset; });
  if (!possible_uses.empty()) {
    ParameterReferences references(function, syntax.source());
    for (const auto node : possible_uses) {
      references.add(node, [&](std::string_view name, bool target) {
        return script_parameter_read(node, name, target, syntax);
      });
    }
    references.resolve(function, shadows);
  }
  for (std::size_t index = 0; index < function.calls.size(); ++index) {
    auto &call = function.calls[index];
    call.supported = call.supported && module_scope && local_names.count(heads[index]) == 0;
  }
}

void add_export(Function &function, std::string name) {
  if (std::find(function.exports.begin(), function.exports.end(), name) == function.exports.end()) {
    function.exports.push_back(std::move(name));
  }
}

void alias_exports(SourceFile &file, TSNode root, const ScriptSyntax &syntax) {
  std::unordered_map<std::string, std::vector<std::size_t>> locals;
  for (std::size_t index = 0; index < file.functions.size(); ++index) {
    if (file.functions[index].eligible) {
      locals[file.functions[index].name].push_back(index);
    }
  }
  const auto record = [&](TSNode local, TSNode exposed) {
    const auto found = locals.find(syntax.property_name(local));
    if (found != locals.end()) {
      for (const auto index : found->second) {
        add_export(file.functions[index],
                   !present(exposed) ? "default" : syntax.property_name(exposed));
      }
    }
  };
  for (const auto node : named_children(root)) {
    if (type(node) != "export_statement" || ts_node_has_error(node) || token(node, "type") ||
        present(field(node, "source"))) {
      continue;
    }
    if (token(node, "default")) {
      const auto value = unparenthesize(field(node, "value"));
      if (type(value) == "identifier") {
        record(value, {});
      }
    }
    for (const auto clause : named_children(node)) {
      if (type(clause) != "export_clause") {
        continue;
      }
      for (const auto item : named_children(clause)) {
        const auto local = field(item, "name");
        const auto alias = field(item, "alias");
        if (present(local) && !token(item, "type")) {
          record(local, present(alias) ? alias : local);
        }
      }
    }
  }
}

void module_imports(SourceFile &file, TSNode root, const ScriptSyntax &syntax,
                    const std::unordered_set<std::size_t> &known_bindings) {
  std::unordered_set<std::string> rebound;
  bool wildcard = false;
  std::vector<TSNode> pending{root};
  while (!pending.empty()) {
    const auto node = pending.back();
    pending.pop_back();
    if (is(node, {"import_statement", "import_from_statement"}) &&
        ts_node_eq(ts_node_parent(node), root)) {
      for (auto binding : imports(node, syntax)) {
        file.imports.push_back(std::move(binding));
      }
    } else if (known_bindings.count(ts_node_start_byte(node)) == 0) {
      const auto names = binding_names(node, syntax);
      rebound.insert(names.begin(), names.end());
    }
    wildcard = wildcard || type(node) == "wildcard_import";
    if (!syntax.nested_scope(node)) {
      append_children(pending, node);
    }
  }
  std::unordered_set<std::string> functions;
  for (const auto &function : file.functions) {
    if (function.eligible) {
      functions.insert(function.name);
    }
  }
  for (const auto &binding : file.imports) {
    if (functions.count(binding.local) != 0) {
      rebound.insert(binding.local);
    }
  }
  file.imports.erase(std::remove_if(file.imports.begin(), file.imports.end(),
                                    [&](const auto &binding) {
                                      return wildcard || rebound.count(binding.local) != 0;
                                    }),
                     file.imports.end());
  for (auto &function : file.functions) {
    if (wildcard || rebound.count(function.name) != 0) {
      function.eligible = false;
      function.exports.clear();
    }
    if (wildcard) {
      for (auto &call : function.calls) {
        call.supported = false;
      }
    }
  }
}

} // namespace

void extract_script(SourceFile &file, TSNode root, std::string_view source) {
  const ScriptSyntax syntax(source, file.language == "python");
  std::vector<TSNode> pending{root};
  std::unordered_set<std::size_t> known_bindings;
  while (!pending.empty()) {
    const auto node = pending.back();
    pending.pop_back();
    append_children(pending, node);
    if (!syntax.function_node(node)) {
      continue;
    }
    const auto definition = syntax.definition(node);
    const auto body = field(node, "body");
    if (!definition || !present(body) || ts_node_is_missing(body)) {
      continue;
    }
    const auto &[name, start] = *definition;
    const auto statement = module_statement(start, root);
    Function function{name,
                      line(start),
                      column(start),
                      static_cast<int>(ts_node_end_point(node).row) + 1,
                      {},
                      {},
                      {},
                      module_binding(start, statement),
                      false,
                      {},
                      {}};
    if (function.eligible) {
      known_bindings.insert(ts_node_start_byte(start));
      if (type(statement) == "export_statement" && !ts_node_has_error(statement)) {
        add_export(function, token(statement, "default") ? "default" : name);
      }
    }
    collect_function(function, node, body, present(statement), syntax);
    file.functions.push_back(std::move(function));
  }
  module_imports(file, root, syntax, known_bindings);
  if (!syntax.python()) {
    alias_exports(file, root, syntax);
  }
}

} // namespace sq
