// Tree-sitter extraction for C, C++, Rust, and Go.

#include "extract.hpp"
#include "uses.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sq {
namespace {

using Nodes = std::vector<TSNode>;

auto type(TSNode node) -> std::string_view {
  return ts_node_is_null(node) ? std::string_view{} : ts_node_type(node);
}

auto is_one_of(std::string_view value, std::initializer_list<std::string_view> choices) -> bool {
  return std::find(choices.begin(), choices.end(), value) != choices.end();
}

auto field(TSNode node, std::string_view name) -> TSNode {
  if (ts_node_is_null(node)) {
    return {};
  }
  return ts_node_child_by_field_name(node, name.data(), static_cast<uint32_t>(name.size()));
}

auto prefer(TSNode first, TSNode second) -> TSNode {
  return ts_node_is_null(first) ? second : first;
}

auto named_children(TSNode node) -> Nodes {
  Nodes result;
  if (ts_node_is_null(node)) {
    return result;
  }
  syntax::Cursor cursor(node);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    const auto child = cursor.node();
    if (ts_node_is_named(child) &&
        !is_one_of(type(child), {"comment", "line_comment", "block_comment"})) {
      result.push_back(child);
    }
  }
  return result;
}

auto first_named(TSNode node) -> TSNode {
  const auto children = named_children(node);
  return children.empty() ? TSNode{} : children.front();
}

auto fields(TSNode node, std::string_view name) -> Nodes {
  Nodes result;
  if (ts_node_is_null(node)) {
    return result;
  }
  for (uint32_t index = 0; index < ts_node_child_count(node); ++index) {
    const auto *label = ts_node_field_name_for_child(node, index);
    if (label != nullptr && label == name) {
      result.push_back(ts_node_child(node, index));
    }
  }
  return result;
}

auto is_definition(std::string_view kind) -> bool {
  return is_one_of(
      kind, {"function_definition", "function_item", "function_declaration", "method_declaration"});
}

auto is_anonymous_function(std::string_view kind) -> bool {
  return is_one_of(kind, {"lambda_expression", "closure_expression", "func_literal"});
}

auto c_name(std::string_view kind) -> bool {
  return is_one_of(kind, {"identifier", "field_identifier", "operator_name", "destructor_name"});
}

auto c_declarator(TSNode node) -> Nodes {
  Nodes parts;
  while (!ts_node_is_null(node)) {
    parts.push_back(node);
    const auto kind = type(node);
    auto inner = field(node, "declarator");
    if (ts_node_is_null(inner) &&
        is_one_of(kind, {"parenthesized_declarator", "reference_declarator", "variadic_declarator",
                         "attributed_declarator"})) {
      inner = first_named(node);
    }
    if (ts_node_is_null(inner) && is_one_of(kind, {"qualified_identifier", "template_function"})) {
      inner = field(node, "name");
    }
    node = inner;
  }
  return parts;
}

auto c_bindings(TSNode declarator) -> Nodes {
  Nodes names;
  for (const TSNode part : c_declarator(declarator)) {
    if (c_name(type(part))) {
      names.push_back(part);
    } else if (type(part) == "structured_binding_declarator") {
      for (const TSNode child : named_children(part)) {
        if (type(child) == "identifier") {
          names.push_back(child);
        }
      }
    }
  }
  return names;
}

auto c_declares_function(TSNode declarator) -> bool {
  const auto parts = c_declarator(declarator);
  const auto inner = std::find_if(parts.rbegin(), parts.rend(), [](TSNode part) {
    return is_one_of(type(part), {"function_declarator", "pointer_declarator",
                                  "reference_declarator", "array_declarator"});
  });
  return inner != parts.rend() && type(*inner) == "function_declarator";
}

auto rust_binding(TSNode pattern) -> TSNode {
  while (is_one_of(type(pattern), {"mut_pattern", "ref_pattern"})) {
    const auto children = named_children(pattern);
    const auto binding = std::find_if(children.begin(), children.end(), [](TSNode child) {
      return type(child) != "mutable_specifier";
    });
    pattern = binding == children.end() ? TSNode{} : *binding;
  }
  return type(pattern) == "identifier" ? pattern : TSNode{};
}

void rust_bindings(TSNode node, Nodes &bindings) {
  const auto kind = type(node);
  if (is_one_of(kind, {"identifier", "shorthand_field_identifier"})) {
    bindings.push_back(node);
  } else if (kind == "field_pattern") {
    rust_bindings(prefer(field(node, "pattern"), field(node, "name")), bindings);
  } else if (is_one_of(kind, {"mut_pattern", "ref_pattern", "reference_pattern", "captured_pattern",
                              "tuple_pattern", "tuple_struct_pattern", "slice_pattern",
                              "struct_pattern", "or_pattern", "match_pattern"})) {
    const auto excluded = prefer(field(node, "type"), field(node, "condition"));
    for (const TSNode child : named_children(node)) {
      if (!ts_node_eq(child, excluded)) {
        rust_bindings(child, bindings);
      }
    }
  }
}

auto plain_target(TSNode node) -> TSNode {
  while (type(node) == "parenthesized_expression") {
    node = first_named(node);
  }
  return type(node) == "identifier" && !ts_node_is_missing(node) ? node : TSNode{};
}

auto start(TSNode node) -> ByteOffset { return ts_node_start_byte(node); }
auto end(TSNode node) -> ByteOffset { return ts_node_end_byte(node); }
auto line(TSNode node) -> int { return static_cast<int>(ts_node_start_point(node).row) + 1; }
auto column(TSNode node) -> int { return static_cast<int>(ts_node_start_point(node).column) + 1; }

auto result_call(TSNode value) -> std::optional<CallSite> {
  while (type(value) == "parenthesized_expression") {
    value = first_named(value);
  }
  if (type(value) != "call_expression" || ts_node_has_error(value)) {
    return std::nullopt;
  }
  return CallSite{start(value), end(value)};
}

auto join(const Names &names, std::size_t limit) -> std::string {
  std::string result;
  for (std::size_t index = 0; index < limit; ++index) {
    if (index > 0) {
      result += "::";
    }
    result += names[index];
  }
  return result;
}

auto is_class(std::string_view kind) -> bool {
  return is_one_of(kind, {"class_specifier", "struct_specifier", "union_specifier"});
}

class Extractor {
public:
  Extractor(SourceFile &file, std::string_view source) : file_(&file), source_(source) {}

  void extract(TSNode root) {
    switch_imports(root);
    if (c_family()) {
      c_file_symbols(root);
    }
    syntax::walk(root, [&](TSNode node, const Nodes &ancestors) {
      const auto kind = type(node);
      if (is_definition(kind)) {
        definition(node, ancestors);
      }
      return kind != "macro_invocation";
    });
  }

private:
  SourceFile *file_;
  std::string_view source_;
  std::unordered_set<std::string> c_values_;
  std::unordered_set<std::string> c_internal_;
  std::unordered_set<std::string> c_classes_;

  auto text(TSNode node) const -> std::string_view {
    return ts_node_is_null(node) ? std::string_view{}
                                 : source_.substr(start(node), end(node) - start(node));
  }

  auto c_family() const -> bool { return file_->language == "c" || file_->language == "cpp"; }

  auto path(TSNode node) const -> Names {
    const auto kind = type(node);
    if (c_name(kind) ||
        is_one_of(kind, {"namespace_identifier", "type_identifier", "crate", "self", "super"})) {
      return {std::string(text(node))};
    }
    if (is_one_of(kind, {"qualified_identifier", "scoped_identifier", "scoped_type_identifier"})) {
      const auto scope = prefer(field(node, "scope"), field(node, "path"));
      auto result = ts_node_is_null(scope) ? Names{""} : path(scope);
      const auto suffix = path(field(node, "name"));
      if (!result.empty() && !suffix.empty()) {
        result.insert(result.end(), suffix.begin(), suffix.end());
        return result;
      }
      return {};
    }
    if (is_one_of(kind, {"template_function", "template_type", "template_method"})) {
      return path(field(node, "name"));
    }
    if (kind == "generic_function") {
      return path(field(node, "function"));
    }
    if (kind == "parenthesized_expression") {
      return path(first_named(node));
    }
    if (kind == "nested_namespace_specifier") {
      Names names;
      for (const auto child : named_children(node)) {
        if (type(child) == "namespace_identifier") {
          names.emplace_back(text(child));
        }
      }
      return names;
    }
    if (kind == "selector_expression") {
      const auto operand = field(node, "operand");
      const auto member = field(node, "field");
      if (type(operand) == "identifier" && !ts_node_is_null(member)) {
        return {std::string(text(operand)), std::string(text(member))};
      }
    }
    return {};
  }

  void rust_use(TSNode node, const Names &prefix) {
    const auto kind = type(node);
    if (kind == "scoped_use_list") {
      const auto scope = path(field(node, "path"));
      if (!scope.empty()) {
        auto full = prefix;
        full.insert(full.end(), scope.begin(), scope.end());
        rust_use(field(node, "list"), full);
      }
    } else if (kind == "use_list") {
      for (const auto child : named_children(node)) {
        rust_use(child, prefix);
      }
    } else {
      const auto parts = path(kind == "use_as_clause" ? field(node, "path") : node);
      if (parts.empty()) {
        return;
      }
      auto full = prefix;
      if (prefix.empty() || parts != Names{"self"}) {
        full.insert(full.end(), parts.begin(), parts.end());
      }
      const auto alias = field(node, "alias");
      const std::string local = ts_node_is_null(alias) ? full.back() : std::string(text(alias));
      file_->imports.push_back({local, join(full, full.size() - 1), full.back()});
    }
  }

  void go_import(TSNode node) {
    const auto name = field(node, "name");
    if (!ts_node_is_null(name) && type(name) != "package_identifier") {
      return;
    }
    const auto quoted = text(field(node, "path"));
    if (quoted.size() < 3 || quoted.find('\\') != std::string_view::npos) {
      return;
    }
    const auto module = quoted.substr(1, quoted.size() - 2);
    const auto slash = module.rfind('/');
    const auto local = ts_node_is_null(name)
                           ? module.substr(slash == std::string_view::npos ? 0 : slash + 1)
                           : text(name);
    file_->imports.push_back({std::string(local), std::string(module), {}});
  }

  void switch_imports(TSNode root) {
    for (const auto child : named_children(root)) {
      if (file_->language == "rust" && type(child) == "use_declaration") {
        rust_use(field(child, "argument"), {});
      } else if (file_->language == "go" && type(child) == "package_clause") {
        file_->package = std::string(text(first_named(child)));
      } else if (file_->language == "go" && type(child) == "import_declaration") {
        syntax::walk(child, [&](TSNode item, const Nodes &) {
          if (type(item) == "import_spec") {
            go_import(item);
          }
          return true;
        });
      }
    }
  }

  auto function_scope(const Nodes &ancestors, Function &function) const -> Names {
    Names scope;
    for (const auto parent : ancestors) {
      const auto kind = type(parent);
      if (is_definition(kind) || is_anonymous_function(kind) ||
          is_one_of(kind, {"impl_item", "trait_item"})) {
        function.eligible = false;
      }
      if (is_class(kind)) {
        function.eligible = false;
      }
      if (is_class(kind) || is_one_of(kind, {"namespace_definition", "mod_item"})) {
        const auto name = path(field(parent, "name"));
        if (kind == "namespace_definition" && name.empty()) {
          function.file_local = true;
        }
        scope.insert(scope.end(), name.begin(), name.end());
      }
    }
    return scope;
  }

  auto c_static(TSNode node) const -> bool {
    const auto children = named_children(node);
    return std::any_of(children.begin(), children.end(), [&](TSNode child) {
      return type(child) == "storage_class_specifier" && text(child) == "static";
    });
  }

  auto c_scope(const Nodes &ancestors) const -> Names {
    Names result;
    for (const auto parent : ancestors) {
      if (is_class(type(parent)) || type(parent) == "namespace_definition") {
        const auto name = path(field(parent, "name"));
        result.insert(result.end(), name.begin(), name.end());
      }
    }
    return result;
  }

  void c_file_symbols(TSNode root) {
    syntax::walk(root, [&](TSNode node, const Nodes &ancestors) {
      const auto kind = type(node);
      if (is_definition(kind) || is_anonymous_function(kind)) {
        return false;
      }
      if (is_class(kind)) {
        auto scope = c_scope(ancestors);
        const auto name = path(field(node, "name"));
        scope.insert(scope.end(), name.begin(), name.end());
        if (!name.empty()) {
          c_classes_.insert(join(scope, scope.size()));
        }
      } else if (is_one_of(kind, {"declaration", "field_declaration"})) {
        auto scope = c_scope(ancestors);
        for (const auto declarator : fields(node, "declarator")) {
          const bool function = c_declares_function(declarator);
          for (const auto name : c_bindings(declarator)) {
            scope.emplace_back(text(name));
            const auto full = join(scope, scope.size());
            scope.pop_back();
            if (!function || kind == "field_declaration") {
              c_values_.insert(full);
            } else if (c_static(node)) {
              c_internal_.insert(full);
            }
          }
        }
      }
      return true;
    });
  }

  auto parameter_nodes(TSNode node) const -> Nodes {
    const auto kind = type(node);
    if (c_family()) {
      if (kind == "identifier") {
        return {node}; // K&R C definitions
      }
      return c_bindings(field(node, "declarator"));
    }
    if (file_->language == "rust") {
      const auto binding = rust_binding(field(node, "pattern"));
      return ts_node_is_null(binding) ? Nodes{} : Nodes{binding};
    }
    return fields(node, "name");
  }

  void parameters(TSNode list, Function &function) const {
    int position = 1;
    for (const auto parameter : named_children(list)) {
      const auto kind = type(parameter);
      if (!is_one_of(kind, {"identifier", "parameter_declaration", "optional_parameter_declaration",
                            "variadic_parameter_declaration", "variadic_parameter", "parameter"}) ||
          type(field(parameter, "pattern")) == "self") {
        continue;
      }
      const auto names = parameter_nodes(parameter);
      for (const auto name : names) {
        if (!ts_node_is_missing(name) && (file_->language != "go" || text(name) != "_")) {
          const bool variadic =
              is_one_of(kind, {"variadic_parameter", "variadic_parameter_declaration"});
          const auto binding =
              variadic ? BindingKind::variadic_positional : BindingKind::positional;
          function.parameters.push_back(
              {std::string(text(name)), position, line(name), column(name), binding});
        }
        ++position;
      }
      if (names.empty()) {
        ++position;
      }
    }
  }

  auto roots(TSNode node) const -> Nodes {
    Nodes result;
    const auto body = field(node, "body");
    for (const auto child : named_children(node)) {
      if (ts_node_eq(child, body) ||
          (c_family() && is_one_of(type(child), {"field_initializer_list", "try_statement"}))) {
        result.push_back(child);
      }
    }
    return result;
  }

  void definition(TSNode node, const Nodes &ancestors) {
    auto name = field(node, "name");
    auto formals = field(node, "parameters");
    auto qualified = TSNode{};
    if (c_family()) {
      for (const auto part : c_declarator(field(node, "declarator"))) {
        const auto kind = type(part);
        if (is_one_of(kind, {"function_declarator", "abstract_function_declarator"})) {
          formals = field(part, "parameters");
        } else if (c_name(kind) || kind == "operator_cast") {
          name = part;
        } else if (kind == "qualified_identifier" && ts_node_is_null(qualified)) {
          qualified = part;
        }
      }
    }
    if (ts_node_is_null(name) || ts_node_is_missing(name) || ts_node_is_null(formals)) {
      return;
    }
    auto name_text = text(name);
    if (type(name) == "operator_cast") {
      name_text = source_.substr(start(name), start(formals) - start(name));
      const auto last = name_text.find_last_not_of(" \t\r\n");
      if (last != std::string_view::npos) {
        name_text = name_text.substr(0, last + 1);
      }
    }
    Function function{std::string(name_text),
                      line(node),
                      column(node),
                      static_cast<int>(ts_node_end_point(node).row) + 1,
                      {},
                      {},
                      {},
                      true,
                      false,
                      false,
                      {},
                      {}};
    auto scope = function_scope(ancestors, function);
    if (type(node) == "method_declaration") {
      function.eligible = false;
    }
    if (!ts_node_is_null(qualified)) {
      auto parts = path(qualified);
      if (!parts.empty()) {
        parts.pop_back();
        if (!parts.empty() && parts.front().empty()) {
          scope.clear();
          parts.erase(parts.begin());
        }
        scope.insert(scope.end(), parts.begin(), parts.end());
      }
    }
    function.scope = join(scope, scope.size());
    if (c_family() && function.eligible) {
      function.eligible = c_classes_.count(function.scope) == 0;
      scope.push_back(function.name);
      function.file_local = function.file_local || c_static(node) ||
                            c_internal_.count(join(scope, scope.size())) != 0;
      scope.pop_back();
    }
    parameters(formals, function);
    gather_body(node, function, scope);
    file_->functions.push_back(std::move(function));
  }

  auto identifiers(TSNode node) const -> Names {
    Names result;
    std::unordered_set<std::string_view> seen;
    Nodes pending{node};
    while (!pending.empty()) {
      const auto part = pending.back();
      pending.pop_back();
      const auto kind = type(part);
      if (kind.empty() || ts_node_is_missing(part) || is_definition(kind) ||
          is_anonymous_function(kind) ||
          is_one_of(kind,
                    {"call_expression", "macro_invocation", "token_tree", "qualified_identifier",
                     "scoped_identifier", "compound_statement", "block"})) {
        continue;
      }
      if (kind == "identifier") {
        const auto name = text(part);
        if ((file_->language != "go" || name != "_") && seen.insert(name).second) {
          result.emplace_back(name);
        }
        continue;
      }
      auto children = named_children(part);
      for (auto child = children.rbegin(); child != children.rend(); ++child) {
        if (ts_node_eq(*child, field(part, "type")) ||
            ts_node_eq(*child, field(part, "type_arguments")) ||
            ts_node_eq(*child, field(part, "field")) ||
            ts_node_eq(*child, field(part, "designator"))) {
          continue;
        }
        if (kind == "keyed_element" && ts_node_eq(*child, field(part, "key"))) {
          const auto literal = ts_node_parent(ts_node_parent(part));
          if (!is_one_of(type(field(literal, "type")), {"map_type", "array_type", "slice_type"})) {
            continue;
          }
        }
        pending.push_back(*child);
      }
    }
    return result;
  }

  auto call(TSNode node, TSNode callee, TSNode list, const Nodes &ancestors) const -> Call {
    Call result{std::string(text(callee)), line(node), column(node), {}};
    result.offset = start(node);
    result.end_offset = end(node);
    result.branches = lifecycle_syntax::branches(node, ancestors);
    const auto target = path(callee);
    result.supported = !target.empty();
    if (type(callee) == "selector_expression" && !target.empty()) {
      result.supported =
          std::any_of(file_->imports.begin(), file_->imports.end(),
                      [&](const Import &item) { return item.local == target.front(); });
    }
    int position = 1;
    for (const auto argument : named_children(list)) {
      if (!ts_node_is_missing(argument)) {
        const bool spread =
            is_one_of(type(argument), {"variadic_argument", "parameter_pack_expansion"});
        const auto binding = spread ? BindingKind::variadic_positional : BindingKind::positional;
        result.arguments.push_back({std::string(text(argument)),
                                    position,
                                    line(argument),
                                    column(argument),
                                    start(argument),
                                    identifiers(argument),
                                    binding});
      }
      ++position;
    }
    return result;
  }

  auto lexical_scope(const Nodes &ancestors) const -> ByteOffset {
    for (auto ancestor = ancestors.rbegin(); ancestor != ancestors.rend(); ++ancestor) {
      const auto parent = *ancestor;
      const auto kind = type(parent);
      if (is_one_of(kind, {"compound_statement", "block", "for_statement"}) ||
          (file_->language != "c" &&
           is_one_of(kind,
                     {"if_statement", "while_statement", "switch_statement", "for_range_loop",
                      "expression_switch_statement", "type_switch_statement", "expression_case",
                      "type_case", "default_case", "communication_case"}))) {
        return end(parent);
      }
    }
    return 0;
  }

  void assign(Function &function, TSNode target, TSNode value, ByteOffset offset,
              TSNode node, const Nodes &ancestors, ByteOffset scope = 0, bool compound = false,
              TSNode context = {}) const {
    if (ts_node_is_null(target) || ts_node_is_missing(target)) {
      return;
    }
    auto name = std::string(text(target));
    if (file_->language == "go" && name == "_") {
      return;
    }
    auto references = identifiers(value);
    if (compound && std::find(references.begin(), references.end(), name) == references.end()) {
      references.insert(references.begin(), name);
    }
    function.assignments.push_back(
        {std::move(name), std::move(references), offset, scope, line(target), column(target),
         compound ? std::nullopt : result_call(value),
         lifecycle_syntax::branches_below(node, prefer(context, target), ancestors)});
  }

  void c_assignments(TSNode node, Function &function, const Nodes &ancestors,
                     std::vector<Assignment> &shadows) const {
    if (type(node) == "declaration") {
      const auto scope = lexical_scope(ancestors);
      for (const auto declarator : fields(node, "declarator")) {
        if (type(declarator) != "init_declarator" && c_declares_function(declarator)) {
          continue;
        }
        const auto value = prefer(field(declarator, "value"), field(node, "value"));
        const auto offset =
            ts_node_is_null(value) ? end(declarator) : std::max(end(declarator), end(value));
        for (const auto binding : c_bindings(declarator)) {
          const auto parent = syntax::parent_below(declarator, binding);
          if (!function.parameters.empty() && scope != 0) {
            const auto name = field(declarator, "declarator");
            const auto visible_from =
                type(declarator) == "init_declarator" ? end(name) : end(declarator);
            shadows.push_back({std::string(text(binding)), {}, visible_from, scope});
          }
          const auto initializer = type(parent) == "structured_binding_declarator" ? TSNode{} : value;
          assign(function, binding, initializer, offset, node, ancestors, scope);
        }
      }
    } else if (is_one_of(type(node), {"for_range_loop", "catch_clause"})) {
      const auto body = field(node, "body");
      if (ts_node_is_null(body)) {
        return;
      }
      auto declarators = fields(node, "declarator");
      if (type(node) == "catch_clause") {
        for (const auto parameter : named_children(field(node, "parameters"))) {
          const auto declarations = fields(parameter, "declarator");
          declarators.insert(declarators.end(), declarations.begin(), declarations.end());
        }
      }
      for (const auto declarator : declarators) {
        for (const auto binding : c_bindings(declarator)) {
          assign(function, binding, {}, start(body), node, ancestors, end(body));
        }
      }
    }
  }

  void rust_assignments(TSNode node, Function &function, const Nodes &ancestors) const {
    const auto pattern = field(node, "pattern");
    if (ts_node_is_null(pattern)) {
      return;
    }
    const auto kind = type(node);
    auto value = TSNode{};
    auto simple = TSNode{};
    auto context = TSNode{};
    auto offset = end(node);
    ByteOffset scope = 0;
    if (kind == "let_declaration") {
      simple = rust_binding(pattern);
      value = field(node, "value");
      scope = lexical_scope(ancestors);
    } else if (kind == "for_expression") {
      const auto body = field(node, "body");
      if (ts_node_is_null(body)) {
        return;
      }
      offset = start(body);
      scope = end(body);
      context = body;
    } else if (kind == "match_arm") {
      const auto body = field(node, "value");
      if (ts_node_is_null(body)) {
        return;
      }
      offset = start(prefer(field(pattern, "condition"), body));
      scope = end(body);
    } else if (kind == "let_condition") {
      auto parent = syntax::parent(ancestors);
      if (type(parent) == "let_chain") {
        parent = ancestors.size() < 2 ? TSNode{} : ancestors[ancestors.size() - 2];
      }
      if (!is_one_of(type(parent), {"if_expression", "while_expression"})) {
        return;
      }
      const auto body = field(parent, type(parent) == "if_expression" ? "consequence" : "body");
      if (ts_node_is_null(body)) {
        return;
      }
      scope = end(body);
      context = body;
    } else {
      return;
    }
    Nodes bindings;
    rust_bindings(pattern, bindings);
    std::unordered_set<std::string_view> names;
    for (const auto binding : bindings) {
      if (names.insert(text(binding)).second) {
        assign(function, binding, ts_node_eq(binding, simple) ? value : TSNode{}, offset, node,
               ancestors, scope, false, context);
      }
    }
  }

  void go_assignments(TSNode node, Function &function, const Nodes &ancestors,
                      ByteOffset body_end) const {
    const auto kind = type(node);
    Nodes targets;
    Nodes values;
    ByteOffset scope = 0;
    bool compound = false;
    if (kind == "var_spec") {
      targets = fields(node, "name");
      values = named_children(field(node, "value"));
      scope = lexical_scope(ancestors);
    } else if (is_one_of(kind, {"short_var_declaration", "assignment_statement", "range_clause"})) {
      targets = named_children(field(node, "left"));
      if (kind != "range_clause") {
        values = named_children(field(node, "right"));
      }
      const auto op = type(field(node, "operator"));
      compound = !op.empty() && op != "=";
      bool declares = kind == "short_var_declaration";
      if (kind == "range_clause") {
        for (uint32_t index = 0; index < ts_node_child_count(node); ++index) {
          declares = declares || type(ts_node_child(node, index)) == ":=";
        }
      }
      if (declares) {
        scope = lexical_scope(ancestors);
      }
    } else {
      return;
    }
    for (std::size_t index = 0; index < targets.size(); ++index) {
      const auto value = targets.size() == values.size() ? values[index] : TSNode{};
      const auto target = plain_target(targets[index]);
      // A short declaration in the function body can update an existing formal.
      const bool updates_formal =
          kind == "short_var_declaration" && scope == body_end && !ts_node_is_null(target) &&
          std::any_of(function.parameters.begin(), function.parameters.end(),
                      [&](const Parameter &parameter) { return parameter.name == text(target); });
      assign(function, target, value, end(node), node, ancestors, updates_formal ? 0 : scope,
             compound);
    }
  }

  void assignments(TSNode node, Function &function, const Nodes &ancestors,
                   std::vector<Assignment> &shadows, ByteOffset body_end) const {
    const auto kind = type(node);
    if (is_one_of(kind, {"assignment_expression", "compound_assignment_expr"})) {
      const auto op = type(field(node, "operator"));
      assign(function, plain_target(field(node, "left")), field(node, "right"), end(node),
             node, ancestors, 0, !op.empty() && op != "=");
    } else if (c_family()) {
      c_assignments(node, function, ancestors, shadows);
    } else if (file_->language == "rust") {
      rust_assignments(node, function, ancestors);
    } else {
      go_assignments(node, function, ancestors, body_end);
    }
  }

  auto return_value(TSNode node, TSNode value, TSNode root, const Nodes &ancestors) const
      -> ReturnValue {
    if (type(value) == "expression_list") {
      const auto values = named_children(value);
      if (values.size() == 1) {
        value = values.front();
      }
    }
    const auto expression = prefer(value, node);
    return {line(node),
            column(node),
            ts_node_is_null(value) ? end(node) : start(value),
            identifiers(value),
            result_call(value),
            lifecycle_syntax::branches_below(root, expression, ancestors),
            end(expression)};
  }

  void explicit_return(TSNode child, TSNode definition, Function &function,
                       const Nodes &ancestors) const {
    lifecycle_syntax::returned_expressions(first_named(child), [&](TSNode value) {
      auto site = return_value(child, value, child, ancestors);
      if (file_->language == "go" && ts_node_is_null(value)) {
        for (const auto result : named_children(field(definition, "result"))) {
          for (const auto name : fields(result, "name")) {
            if (text(name) != "_") {
              site.identifiers.emplace_back(text(name));
            }
          }
        }
      }
      function.returns.push_back(std::move(site));
    });
  }

  void rust_tail_returns(TSNode body, Function &function) const {
    Nodes pending{body};
    while (!pending.empty()) {
      const auto value = pending.back();
      pending.pop_back();
      const auto kind = type(value);
      if (kind == "block") {
        const auto children = named_children(value);
        if (!children.empty()) {
          pending.push_back(children.back());
        }
      } else if (kind == "expression_statement") {
        const auto count = ts_node_child_count(value);
        if (count > 0 && type(ts_node_child(value, count - 1)) != ";") {
          pending.push_back(first_named(value));
        }
      } else if (kind == "if_expression") {
        if (const auto alternative = field(value, "alternative"); !ts_node_is_null(alternative)) {
          pending.push_back(first_named(alternative));
          pending.push_back(field(value, "consequence"));
        }
      } else if (kind == "match_expression") {
        const auto arms = named_children(field(value, "body"));
        for (auto arm = arms.rbegin(); arm != arms.rend(); ++arm) {
          pending.push_back(field(*arm, "value"));
        }
      } else if (!kind.empty() &&
                 !is_one_of(kind, {"return_expression", "let_declaration", "empty_statement",
                                   "break_expression", "continue_expression", "loop_expression",
                                   "while_expression", "for_expression", "macro_invocation"}) &&
                 kind.find("_item") == std::string_view::npos) {
        function.returns.push_back(return_value(value, value, body, {}));
      }
    }
  }

  auto parameter_read(TSNode node, const Nodes &ancestors, bool target) const -> bool {
    auto parent = ancestors.rbegin();
    if (target) {
      auto assignment = parent;
      while (assignment != ancestors.rend() &&
             is_one_of(type(*assignment), {"expression_list", "parenthesized_expression"})) {
        ++assignment;
      }
      const auto op =
          assignment == ancestors.rend() ? std::string_view{} : type(field(*assignment, "operator"));
      if (op.empty() || op == "=" || op == ":=") {
        return false;
      }
    }
    for (; parent != ancestors.rend(); node = *parent++) {
      const auto kind = type(*parent);
      if (is_definition(kind) || is_one_of(kind, {"block", "compound_statement"})) {
        return true;
      }
      if (is_one_of(kind, {"qualified_identifier", "scoped_identifier", "token_tree",
                           "parameter_declaration", "attribute_item", "use_declaration",
                           "type_alias_declaration", "type_spec"}) ||
          is_class(kind) || ts_node_eq(node, field(*parent, "type")) ||
          ts_node_eq(node, field(*parent, "type_arguments")) ||
          ts_node_eq(node, field(*parent, "field")) ||
          ts_node_eq(node, field(*parent, "designator")) ||
          ts_node_eq(node, field(*parent, "pattern"))) {
        return false;
      }
      if (kind == "keyed_element" && ts_node_eq(node, field(*parent, "key"))) {
        const auto literal = ancestors.rend() - parent > 2 ? *(parent + 2) : TSNode{};
        if (!is_one_of(type(field(literal, "type")), {"map_type", "array_type", "slice_type"})) {
          return false;
        }
      }
      if ((kind == "short_var_declaration" || kind == "range_clause") &&
          ts_node_eq(node, field(*parent, "left"))) {
        return false;
      }
    }
    return true;
  }

  void gather_body(TSNode node, Function &function, const Names &scope) const {
    std::vector<std::pair<ByteOffset, Names>> sites;
    std::vector<Assignment> shadows;
    const auto body = field(node, "body");
    const auto body_end = ts_node_is_null(body) ? 0 : end(body);
    const auto body_roots = roots(node);
    for (const auto root : body_roots) {
      syntax::walk(root, [&](TSNode child, const Nodes &ancestors) {
        const auto kind = type(child);
        if (is_definition(kind) || is_anonymous_function(kind) || kind == "macro_invocation") {
          return false;
        }
        if (kind == "call_expression") {
          const auto callee = field(child, "function");
          const auto list = field(child, "arguments");
          if (!ts_node_is_null(callee) && !ts_node_is_missing(callee) && !ts_node_is_null(list)) {
            function.calls.push_back(call(child, callee, list, ancestors));
            sites.emplace_back(start(callee), path(callee));
          }
        }
        assignments(child, function, ancestors, shadows, body_end);
        if (is_one_of(kind, {"return_statement", "return_expression"})) {
          explicit_return(child, node, function, ancestors);
        }
        return true;
      });
    }
    std::stable_sort(
        function.assignments.begin(), function.assignments.end(),
        [](const Assignment &left, const Assignment &right) { return left.offset < right.offset; });
    if (!function.parameters.empty()) {
      ParameterReferences references(function, source_);
      for (const auto root : body_roots) {
        syntax::walk(root, [&](TSNode child, const Nodes &ancestors) {
          const auto kind = type(child);
          if (kind == "identifier") {
            references.add(child, [&](std::string_view /*name*/, bool target) {
              return parameter_read(child, ancestors, target);
            });
          }
          return !is_definition(kind) && !is_anonymous_function(kind) && kind != "macro_invocation";
        });
      }
      references.resolve(function, shadows);
    }
    if (file_->language == "rust") {
      rust_tail_returns(field(node, "body"), function);
      std::stable_sort(function.returns.begin(), function.returns.end(),
                       [](const ReturnValue &left, const ReturnValue &right) {
                         return left.offset < right.offset;
                       });
    }
    suppress_shadowed(node, function, sites, scope);
  }

  auto c_value_shadows(const Names &target, const Names &scope) const -> bool {
    if (c_values_.empty() || target.empty()) {
      return false;
    }
    if (target.front().empty()) {
      const Names absolute(target.begin() + 1, target.end());
      return c_values_.count(join(absolute, absolute.size())) != 0;
    }
    const auto tail = join(target, target.size());
    for (std::size_t size = scope.size(); size > 0; --size) {
      if (c_values_.count(join(scope, size) + "::" + tail) != 0) {
        return true;
      }
    }
    return c_values_.count(tail) != 0;
  }

  void suppress_shadowed(TSNode node, Function &function,
                         const std::vector<std::pair<ByteOffset, Names>> &sites,
                         const Names &scope) const {
    std::unordered_map<std::string_view, ByteOffset> bound;
    for (const auto &parameter : function.parameters) {
      bound[parameter.name] = end(node);
    }
    if (file_->language == "go") {
      for (const std::string_view field_name : {"receiver", "result"}) {
        for (const auto parameter : named_children(field(node, field_name))) {
          for (const auto name : fields(parameter, "name")) {
            bound[text(name)] = end(node);
          }
        }
      }
    }
    auto assignment = function.assignments.begin();
    for (std::size_t index = 0; index < sites.size(); ++index) {
      const auto &[offset, target] = sites[index];
      while (assignment != function.assignments.end() && assignment->offset <= offset) {
        auto &scope = bound[assignment->name];
        scope = std::max(scope, assignment->scope_end == 0 ? end(node) : assignment->scope_end);
        ++assignment;
      }
      if (!target.empty() && (target.size() == 1 || file_->language == "go")) {
        const auto found = bound.find(target.front());
        if (found != bound.end() && found->second > offset) {
          function.calls[index].supported = false;
        }
      }
      if (function.calls[index].supported && c_value_shadows(target, scope)) {
        function.calls[index].supported = false;
      }
    }
  }
};

} // namespace

void extract_compiled(SourceFile &file, TSNode root, std::string_view source) {
  Extractor(file, source).extract(root);
}

} // namespace sq
