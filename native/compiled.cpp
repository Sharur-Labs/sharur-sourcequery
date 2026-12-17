// Tree-sitter extraction for C, C++, Rust, and Go.

#include "cpp_names.hpp"
#include "extract.hpp"
#include "uses.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <memory>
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

auto is_named_content(TSNode node) -> bool {
  return ts_node_is_named(node) &&
         !is_one_of(type(node), {"comment", "line_comment", "block_comment"});
}

auto named_children(TSNode node) -> Nodes {
  Nodes result;
  const auto count = ts_node_is_null(node) ? 0 : ts_node_named_child_count(node);
  if (count == 0) {
    return result;
  }
  if (count == 1) {
    const auto child = ts_node_named_child(node, 0);
    if (is_named_content(child)) {
      result.push_back(child);
    }
    return result;
  }
  result.reserve(count);
  syntax::Cursor cursor(node);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    const auto child = cursor.node();
    if (is_named_content(child)) {
      result.push_back(child);
    }
  }
  return result;
}

auto first_named(TSNode node) -> TSNode {
  if (ts_node_is_null(node)) {
    return {};
  }
  const auto first = ts_node_named_child(node, 0);
  if (ts_node_is_null(first) || is_named_content(first)) {
    return first;
  }
  syntax::Cursor cursor(node);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    const auto child = cursor.node();
    if (is_named_content(child)) {
      return child;
    }
  }
  return {};
}

auto fields(TSNode node, std::string_view name) -> Nodes {
  Nodes result;
  if (ts_node_is_null(node)) {
    return result;
  }
  syntax::Cursor cursor(node);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    if (cursor.field_name() == name) {
      result.push_back(cursor.node());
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

struct CppReceiver {
  ByteOffset begin, end;
  std::string owner;
  bool pointer;
  std::optional<CallSite> initializer = std::nullopt;
  bool imported_type = false;
  bool possible_declaration = false;
};

using CppBindings = std::unordered_map<std::string_view, std::vector<CppReceiver>>;
using CppTypeShadows = std::unordered_map<std::string_view, ByteOffset>;
constexpr std::string_view cpp_using_directive = "using namespace";

auto visible_cpp_receiver(const CppBindings &bindings, std::string_view name, ByteOffset offset,
                          bool include_possible_declarations = false)
    -> const CppReceiver * {
  const auto found = bindings.find(name);
  if (found == bindings.end()) {
    return nullptr;
  }
  const CppReceiver *result = nullptr;
  for (const auto &binding : found->second) {
    if ((!binding.possible_declaration || include_possible_declarations) &&
        binding.begin <= offset && offset < binding.end &&
        (result == nullptr || binding.begin >= result->begin)) {
      result = &binding;
    }
  }
  return result;
}

auto cpp_type_path(TSNode node) -> bool {
  const auto kind = type(node);
  if (kind == "qualified_identifier") {
    const auto scope = field(node, "scope");
    return (ts_node_is_null(scope) || cpp_type_path(scope)) && cpp_type_path(field(node, "name"));
  }
  return is_one_of(kind, {"type_identifier", "namespace_identifier"});
}

auto intern_cpp_name(Names &names, std::string_view name) -> std::uint32_t {
  if (name.empty()) {
    return 0;
  }
  const auto found = std::find(names.begin(), names.end(), name);
  if (found == names.end()) {
    names.emplace_back(name);
    return static_cast<std::uint32_t>(names.size());
  }
  return static_cast<std::uint32_t>(found - names.begin()) + 1;
}

class Extractor {
public:
  Extractor(SourceFile &file, std::string_view source) : file_(&file), source_(source) {}

  void extract(TSNode root) {
    switch_imports(root);
    if (cpp()) {
      cpp_usings_ = CppUsingDeclarations(root, source_);
    }
    if (c_family()) {
      c_file_symbols(root);
    }
    syntax::walk(root, [&](TSNode node, const Nodes &ancestors) {
      const auto kind = type(node);
      // Rust foreign functions have signatures but no implementation here.
      // Keep the declaration for navigation without making it a local target.
      const bool foreign = file_->language == "rust" && kind == "function_signature_item" &&
                           ancestors.size() >= 2 &&
                           type(ancestors[ancestors.size() - 2]) == "foreign_mod_item";
      if (is_definition(kind) || foreign || kind == "closure_expression") {
        definition(node, ancestors);
      } else if (file_->language == "rust" && is_one_of(kind, {"const_item", "static_item"}) &&
                 text(node).find("unsafe") != std::string_view::npos &&
                 std::none_of(ancestors.begin(), ancestors.end(), [](TSNode parent) {
                   return is_definition(type(parent)) || is_anonymous_function(type(parent));
                 })) {
        // A module initializer can contain an unsafe block outside any fn.
        Function init{};
        init.name = "<initializer>";
        init.line = line(node);
        init.column = column(node);
        init.end_line = static_cast<int>(ts_node_end_point(node).row) + 1;
        init.syntax_end = end(node);
        init.eligible = false;
        gather_body(node, init, {}, {}, false, false);
        if (!init.calls.empty()) {
          file_->functions.push_back(std::move(init));
        }
      }
      return kind != "macro_invocation";
    });
    if (c_family()) {
      local_macros(root);
    }
  }

private:
  SourceFile *file_;
  std::string_view source_;
  std::unordered_set<std::string> c_values_;
  std::unordered_set<std::string> c_internal_;
  std::unordered_set<std::string> c_classes_;
  std::unordered_set<std::string> cpp_static_methods_;
  CppUsingDeclarations cpp_usings_;

  auto text(TSNode node) const -> std::string_view {
    return ts_node_is_null(node) ? std::string_view{}
                                 : source_.substr(start(node), end(node) - start(node));
  }

  auto c_family() const -> bool { return file_->language == "c" || file_->language == "cpp"; }
  auto cpp() const -> bool { return file_->language == "cpp"; }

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

  auto cpp_unsupported_definition(const Nodes &ancestors) const -> bool {
    return std::any_of(ancestors.begin(), ancestors.end(), [](TSNode parent) {
      return is_definition(type(parent)) ||
             is_one_of(type(parent), {"template_declaration", "friend_declaration"});
    });
  }

  auto cpp_lexical_class(const Nodes &ancestors) const -> TSNode {
    const auto owner = std::find_if(ancestors.rbegin(), ancestors.rend(),
                                    [](TSNode node) { return is_class(type(node)); });
    return owner == ancestors.rend() ? TSNode{} : *owner;
  }

  auto cpp_file_local(const Nodes &ancestors) const -> bool {
    return std::any_of(ancestors.begin(), ancestors.end(), [](TSNode parent) {
      return type(parent) == "namespace_definition" &&
             ts_node_is_null(field(parent, "name"));
    });
  }

  auto cpp_has_child(TSNode node, std::string_view kind) const -> bool {
    for (auto i = 0U; i < ts_node_child_count(node); ++i) {
      if (type(ts_node_child(node, i)) == kind) {
        return true;
      }
    }
    return false;
  }

  void cpp_record_methods(TSNode node, const Nodes &ancestors,
                          std::unordered_set<std::string> &seen) {
    const auto owner = cpp_lexical_class(ancestors);
    if (ts_node_is_null(field(owner, "name")) ||
        std::any_of(ancestors.begin(), ancestors.end(), [](TSNode parent) {
          return is_definition(type(parent)) || type(parent) == "friend_declaration";
        })) {
      return;
    }
    const auto scope = c_scope(ancestors);
    const auto owner_name = join(scope, scope.size());
    const bool final_class = cpp_has_child(owner, "virtual_specifier");
    for (const auto declarator : fields(node, "declarator")) {
      if (!c_declares_function(declarator)) {
        continue;
      }
      const auto parts = c_declarator(declarator);
      if (parts.empty() || !c_name(type(parts.back()))) {
        continue;
      }
      const auto name = std::string(text(parts.back()));
      const auto full = owner_name + "::" + name;
      const auto duplicate = !seen.insert(full).second;
      if (!duplicate) {
        file_->cpp_declared_members.push_back(full);
      }
      const auto virtual_method =
          cpp_has_child(node, "virtual") || std::any_of(parts.begin(), parts.end(), [&](TSNode part) {
            return cpp_has_child(part, "virtual_specifier");
          });
      // A final receiver has no derived overrides. Its own definition is
      // still subject to the same declaration and overload checks.
      if (duplicate || (virtual_method && !final_class) || cpp_unsupported_definition(ancestors)) {
        file_->cpp_blocked_members.push_back(full);
      }
      if (c_static(node) && cpp_static_methods_.insert(full).second) {
        file_->cpp_static_members.push_back(full);
      }
    }
  }

  // Parse only the replacement text, never run a project's preprocessor.
  // Rebasing the tree keeps all argument and return spans in the original file.
  void macro_body(TSParser *parser, TSNode macro, TSNode expansion) {
    const auto name = field(macro, "name");
    const auto params = field(macro, "parameters");
    const auto value = field(macro, "value");
    const auto replacement = text(value);
    if (replacement.empty() || replacement.find_first_of("#\\\n\r") != std::string_view::npos ||
        text(params).find("...") != std::string_view::npos || ts_node_has_error(macro)) {
      return;
    }
    const bool generated = !ts_node_is_null(expansion);
    const std::string prefix = generated ? "" : "void f(){";
    auto point = ts_node_start_point(value);
    if (point.column < prefix.size()) {
      return;
    }
    const auto input = prefix + std::string(replacement) + (generated ? "" : ";}");
    const std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree(
        ts_parser_parse_string(parser, nullptr, input.data(), static_cast<uint32_t>(input.size())),
        ts_tree_delete);
    if (!tree) {
      return;
    }
    point.column -= prefix.size();
    const auto root = ts_tree_root_node_with_offset(tree.get(), start(value) - prefix.size(), point);
    const auto node = first_named(root);
    if (ts_node_has_error(root) || named_children(root).size() != 1 ||
        type(node) != "function_definition") {
      return;
    }
    if (generated) {
      // A sole macro parameter substitutes the function name exactly once.
      const auto formals = named_children(params);
      const auto declarator = field(node, "declarator");
      const auto identifier = field(declarator, "declarator");
      if (formals.size() != 1 || type(identifier) != "identifier" ||
          text(identifier) != text(formals.front())) {
        return;
      }
      bool repeated = false;
      syntax::walk(node, [&](TSNode part, const Nodes &) {
        if (!ts_node_eq(part, identifier) && text(part) == text(identifier)) {
          repeated = true;
        }
        return !repeated;
      });
      if (!repeated) {
        const auto size = file_->functions.size();
        definition(node, {});
        if (file_->functions.size() != size) {
          auto &function = file_->functions.back();
          function.name = std::string(text(expansion));
          function.file_local = true;
        }
      }
      return;
    }
    const auto body = field(node, "body");
    const auto statement = first_named(body);
    auto expression = first_named(statement);
    while (type(expression) == "parenthesized_expression") {
      expression = first_named(expression);
    }
    if (named_children(body).size() != 1 || type(statement) != "expression_statement" ||
        type(expression) != "call_expression") {
      return;
    }
    const auto callee = field(expression, "function");
    const auto target = path(callee);
    if (target.empty() || text(callee) == text(name)) {
      return;
    }
    Function function{};
    function.name = std::string(text(name));
    function.file_local = true;
    function.line = function.end_line = line(name);
    function.column = column(name);
    parameters(params, function);
    for (const auto &param : function.parameters) {
      if (param.name == target.front()) {
        return; // The invocation chooses the callee.
      }
    }
    Names scope;
    gather_body(node, function, scope, params, false, false);
    function.returns.push_back({line(expression), column(expression), start(expression), {},
                                result_call(expression), {}, end(expression)});
    file_->functions.push_back(std::move(function));
  }

  void local_macros(TSNode root) {
    if (source_.find('#') == std::string_view::npos) {
      return;
    }
    std::unordered_map<std::string_view, TSNode> macros, expansions;
    std::unordered_set<std::string_view> blocked;
    syntax::walk(root, [&](TSNode node, const Nodes &ancestors) {
      const auto kind = type(node);
      if (kind == "preproc_function_def" || kind == "preproc_def") {
        const auto name = text(field(node, "name"));
        if (ancestors.size() != 1 || kind != "preproc_function_def" ||
            !macros.emplace(name, node).second) {
          blocked.insert(name);
        }
      } else if (kind == "preproc_call" && text(field(node, "directive")) == "#undef") {
        const auto name = text(field(node, "argument"));
        blocked.insert(name.substr(0, name.find_first_of(" \t/")));
      } else if (kind == "expression_statement" && ancestors.size() == 1) {
        const auto invocation = first_named(node);
        const auto name = text(field(invocation, "function"));
        if (type(invocation) == "call_expression" && macros.count(name)) {
          const auto args = named_children(field(invocation, "arguments"));
          if (args.size() != 1 || type(args.front()) != "identifier" ||
              !expansions.emplace(name, args.front()).second) {
            blocked.insert(name);
          }
        }
      }
      return kind == "translation_unit" || kind.substr(0, 8) == "preproc_" ||
             kind == "namespace_definition" || kind == "declaration_list";
    });
    if (macros.empty()) {
      return;
    }
    std::unordered_set<std::string_view> used;
    for (const auto &function : file_->functions) {
      for (const auto &site : function.calls) {
        const auto found = macros.find(site.callee);
        if (found != macros.end()) {
          used.insert(found->first);
          if (site.offset < end(found->second) ||
              site.arguments.size() != named_children(field(found->second, "parameters")).size()) {
            blocked.insert(found->first);
          }
        }
      }
    }
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(),
                                                                     ts_parser_delete);
    if (!parser || !ts_parser_set_language(parser.get(), ts_node_language(root))) {
      return;
    }
    const auto original = file_->functions.size();
    for (const auto &[name, macro] : macros) {
      const auto generated = expansions.find(name);
      if (!blocked.count(name) && (used.count(name) || generated != expansions.end())) {
        macro_body(parser.get(), macro, generated == expansions.end() ? TSNode{} : generated->second);
      }
    }
    if (original != file_->functions.size()) {
      std::stable_sort(file_->functions.begin(), file_->functions.end(),
                       [](const Function &a, const Function &b) { return a.line < b.line; });
    }
  }

  void c_file_symbols(TSNode root) {
    std::unordered_set<std::string> cpp_methods;
    std::unordered_set<std::string> cpp_classes, cpp_local_classes;
    std::unordered_set<std::string> cpp_class_definitions, cpp_repeated_classes;
    syntax::walk(root, [&](TSNode node, const Nodes &ancestors) {
      const auto kind = type(node);
      if (cpp() && is_one_of(kind, {"function_definition", "declaration", "field_declaration"})) {
        cpp_record_methods(node, ancestors, cpp_methods);
      }
      if (is_definition(kind) || is_anonymous_function(kind)) {
        return false;
      }
      if (cpp() && ((kind == "using_declaration" && cpp_has_child(node, "namespace")) ||
                    (kind == "namespace_definition" && cpp_has_child(node, "inline")))) {
        const auto scope = c_scope(ancestors);
        file_->cpp_return_blocked_factories.push_back(join(scope, scope.size()) + "::");
      } else if (cpp() && kind == "namespace_definition") {
        const auto name = field(node, "name");
        if (type(name) == "nested_namespace_specifier" &&
            (cpp_has_child(name, "inline") || cpp_has_child(name, "nested_namespace_specifier"))) {
          auto scope = c_scope(ancestors);
          scope.emplace_back(text(first_named(name)));
          file_->cpp_return_blocked_factories.push_back(join(scope, scope.size()) + "::");
        }
      }
      if (is_class(kind)) {
        auto scope = c_scope(ancestors);
        const auto name = path(field(node, "name"));
        scope.insert(scope.end(), name.begin(), name.end());
        if (!name.empty()) {
          const auto full = join(scope, scope.size());
          c_classes_.insert(full);
          if (cpp() && !cpp_unsupported_definition(ancestors)) {
            if (!ts_node_is_null(field(node, "body")) &&
                !cpp_class_definitions.insert(full).second) {
              cpp_repeated_classes.insert(full);
            }
            const bool local = cpp_file_local(ancestors);
            auto &seen = local ? cpp_local_classes : cpp_classes;
            auto &classes = local ? file_->cpp_local_classes : file_->cpp_classes;
            if (seen.insert(full).second) {
              classes.push_back(full);
            }
            const bool final_class = cpp_has_child(node, "virtual_specifier");
            for (const auto child : named_children(node)) {
              if (type(child) != "base_class_clause") {
                continue;
              }
              for (const auto base : named_children(child)) {
                if (cpp_type_path(base)) {
                  const auto parts = path(base);
                  if (!parts.empty()) {
                    file_->cpp_bases.push_back({full, join(parts, parts.size()), final_class});
                  }
                } else if (!is_one_of(type(base), {"access_specifier", "attribute_declaration"})) {
                  file_->cpp_bases.push_back({full, {}, final_class});
                }
              }
            }
          }
        }
      } else if (cpp() && is_one_of(kind, {"alias_declaration", "namespace_alias_definition",
                                           "type_definition"})) {
        auto scope = c_scope(ancestors);
        auto aliases = fields(node, kind == "type_definition" ? "declarator" : "name");
        for (auto alias : aliases) {
          if (kind == "type_definition") {
            const auto parts = c_declarator(alias);
            alias = parts.back();
          }
          scope.emplace_back(text(alias));
          file_->cpp_blocked_members.push_back(join(scope, scope.size()) + "::");
          scope.pop_back();
        }
      } else if (cpp() && kind == "using_declaration" &&
                 !ts_node_is_null(field(cpp_lexical_class(ancestors), "name"))) {
        const auto name = path(first_named(node));
        if (name.size() > 1) {
          auto scope = c_scope(ancestors);
          scope.push_back(name.back());
          file_->cpp_return_blocked_factories.push_back(join(scope, scope.size()));
        }
      } else if (is_one_of(kind, {"declaration", "field_declaration"})) {
        auto scope = c_scope(ancestors);
        for (const auto declarator : fields(node, "declarator")) {
          const bool function = c_declares_function(declarator);
          for (const auto name : c_bindings(declarator)) {
            scope.emplace_back(text(name));
            const auto full = join(scope, scope.size());
            scope.pop_back();
            if (!function || (!cpp() && kind == "field_declaration")) {
              c_values_.insert(full);
              if (cpp() && kind == "field_declaration" &&
                  !ts_node_is_null(field(cpp_lexical_class(ancestors), "name"))) {
                file_->cpp_blocked_members.push_back(full);
                cpp_record_field(node, declarator, name, ancestors, scope);
              }
            } else {
              if (c_static(node)) {
                c_internal_.insert(full);
              }
              if (cpp() && ts_node_is_null(cpp_lexical_class(ancestors))) {
                file_->cpp_return_blocked_factories.push_back(full);
              }
            }
          }
        }
      }
      return true;
    });
    auto &typed_fields = file_->cpp_fields;
    if (!cpp_repeated_classes.empty()) {
      typed_fields.erase(std::remove_if(typed_fields.begin(), typed_fields.end(),
                                        [&](const CppField &field) {
                                          return cpp_repeated_classes.count(field.owner) != 0;
                                        }),
                         typed_fields.end());
    }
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
      if (type(node) == "identifier") {
        return {node};
      }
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
    const auto body = field(node, is_one_of(type(node), {"const_item", "static_item"})
                                      ? "value" : "body");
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
    const bool closure = type(node) == "closure_expression";
    if ((!closure && (ts_node_is_null(name) || ts_node_is_missing(name))) ||
        ts_node_is_null(formals)) {
      return;
    }
    auto name_text = closure ? std::string_view("<closure>") : text(name);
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
    function.syntax_end = end(node);
    if (closure || type(node) == "method_declaration" || type(node) == "function_signature_item") {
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
    const bool cpp_unproven = cpp() && cpp_unsupported_definition(ancestors);
    if (cpp()) {
      const auto owner = cpp_lexical_class(ancestors);
      function.cpp_template = type(syntax::parent(ancestors)) == "template_declaration";
      function.member = !cpp_unproven &&
                        ((!ts_node_is_null(field(owner, "name")) && ts_node_is_null(qualified)) ||
                         c_classes_.count(function.scope) != 0);
      function.static_member =
          function.member &&
          (c_static(node) ||
           cpp_static_methods_.count(function.scope + "::" + function.name) != 0);
      if (!cpp_unproven) {
        function.cpp_return_type = cpp_return_type(node, ancestors, function.scope);
      }
    }
    if (c_family() && function.eligible) {
      function.eligible = c_classes_.count(function.scope) == 0 &&
                          (!cpp_unproven || ts_node_is_null(cpp_lexical_class(ancestors)));
      scope.push_back(function.name);
      if (!function.member) {
        function.file_local = function.file_local || c_static(node) ||
                              c_internal_.count(join(scope, scope.size())) != 0;
      }
      scope.pop_back();
    }
    parameters(formals, function);
    gather_body(node, function, scope, formals, cpp_unproven,
                function.member || !ts_node_is_null(qualified));
    file_->functions.push_back(std::move(function));
  }

  auto identifiers(TSNode node) const -> Names {
    if (ts_node_is_null(node) || ts_node_is_missing(node)) {
      return {};
    }
    if (type(node) == "identifier") {
      const auto name = text(node);
      return file_->language == "go" && name == "_" ? Names{} : Names{std::string(name)};
    }
    if (ts_node_named_child_count(node) == 0) {
      return {};
    }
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
      const auto children = named_children(part);
      if (children.empty()) {
        continue;
      }
      const auto declared_type = field(part, "type");
      const auto type_arguments = field(part, "type_arguments");
      const auto member = field(part, "field");
      const auto designator = field(part, "designator");
      for (auto child = children.rbegin(); child != children.rend(); ++child) {
        if (ts_node_eq(*child, declared_type) || ts_node_eq(*child, type_arguments) ||
            ts_node_eq(*child, member) || ts_node_eq(*child, designator)) {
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

  auto call(TSNode node, TSNode callee, TSNode list, const Nodes &ancestors,
            const Names &target) const -> Call {
    const auto point = ts_node_start_point(node);
    Call result{std::string(text(callee)), static_cast<int>(point.row) + 1,
                static_cast<int>(point.column) + 1, {}};
    result.offset = start(node);
    result.end_offset = end(node);
    result.branches = lifecycle_syntax::branches(node, ancestors);
    result.supported = !target.empty();
    int position = 1;
    for (const auto argument : named_children(list)) {
      if (!ts_node_is_missing(argument)) {
        const bool spread =
            is_one_of(type(argument), {"variadic_argument", "parameter_pack_expansion"});
        const auto binding = spread ? BindingKind::variadic_positional : BindingKind::positional;
        const auto point = ts_node_start_point(argument);
        result.arguments.push_back({std::string(text(argument)),
                                    position,
                                    static_cast<int>(point.row) + 1,
                                    static_cast<int>(point.column) + 1,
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

  auto cpp_declaration_end(TSNode declaration, const Nodes &ancestors) const -> ByteOffset {
    const auto parent = syntax::parent(ancestors);
    if (type(parent) == "else_clause" || ts_node_eq(field(parent, "body"), declaration) ||
        ts_node_eq(field(parent, "consequence"), declaration)) {
      return end(declaration);
    }
    return lexical_scope(ancestors);
  }

  auto cpp_receiver_type(TSNode declaration, const CppTypeShadows &shadows,
                         bool use_imported = true, bool *imported_type = nullptr) const
      -> std::string {
    const auto declared = field(declaration, "type");
    if (!cpp_type_path(declared) || ts_node_has_error(declared)) {
      return {};
    }
    const auto names = path(declared);
    if (names.empty()) {
      return {};
    }
    const auto local = shadows.find(names.front());
    if (local != shadows.end() && start(declared) < local->second) {
      return {};
    }
    if (!names.front().empty()) {
      const auto imported = cpp_usings_.lookup(names.front(), start(declared));
      if (imported.ambiguous || (imported && !use_imported)) {
        return {};
      }
      if (imported) {
        if (imported_type != nullptr) {
          *imported_type = true;
        }
        auto qualified = imported.qualified();
        for (auto name = names.begin() + 1; name != names.end(); ++name) {
          qualified += "::" + *name;
        }
        return qualified;
      }
    }
    return join(names, names.size());
  }

  auto cpp_return_type(TSNode definition, const Nodes &ancestors,
                       const std::string &function_scope) const -> CppReturnType {
    const auto declared = field(definition, "type");
    if (type(declared) != "placeholder_type_specifier" && !cpp_type_path(declared)) {
      return {};
    }
    if (std::any_of(ancestors.begin(), ancestors.end(), [&](TSNode parent) {
          const auto name = field(parent, "name");
          return type(parent) == "namespace_definition" &&
                 type(name) == "nested_namespace_specifier" &&
                 cpp_has_child(name, "nested_namespace_specifier");
        })) {
      return {};
    }
    // The function node is inside any pointer/reference layers of the result.
    // Layers inside it belong to the name or denote a more complex declarator.
    auto declarator = field(definition, "declarator");
    unsigned pointers = 0;
    while (is_one_of(type(declarator), {"pointer_declarator", "reference_declarator"})) {
      pointers += type(declarator) == "pointer_declarator";
      declarator = prefer(field(declarator, "declarator"), first_named(declarator));
    }
    if (type(declarator) != "function_declarator" || ts_node_has_error(declarator)) {
      return {};
    }
    const auto parameters = named_children(field(declarator, "parameters"));
    const bool void_parameter =
        parameters.size() == 1 && type(parameters.front()) == "parameter_declaration" &&
        text(field(parameters.front(), "type")) == "void" &&
        ts_node_is_null(field(parameters.front(), "declarator"));
    if (!void_parameter &&
        std::any_of(parameters.begin(), parameters.end(), [](TSNode parameter) {
          return type(parameter) != "optional_parameter_declaration";
        })) {
      return {};
    }
    auto name = field(declarator, "declarator");
    while (type(name) == "qualified_identifier") {
      const auto qualifier = field(name, "scope");
      if (!ts_node_is_null(qualifier) && !cpp_type_path(qualifier)) {
        return {};
      }
      name = field(name, "name");
    }
    if (!is_one_of(type(name), {"identifier", "field_identifier"})) {
      return {};
    }

    const auto scope = c_scope(ancestors);
    auto owner_scope = join(scope, scope.size());
    auto declaration = definition;
    for (const auto part : named_children(declarator)) {
      if (type(part) != "trailing_return_type") {
        continue;
      }
      declaration = first_named(part);
      auto result = field(declaration, "declarator");
      while (!ts_node_is_null(result)) {
        if (type(result) == "abstract_pointer_declarator") {
          ++pointers;
          result = field(result, "declarator");
        } else if (type(result) == "abstract_reference_declarator") {
          result = first_named(result);
        } else {
          return {};
        }
      }
      break;
    }
    if (pointers > 1) {
      return {};
    }
    const bool trailing = !ts_node_eq(declaration, definition);
    const auto owner = cpp_receiver_type(declaration, {}, false);
    const auto index = intern_cpp_name(file_->receiver_types, owner);
    return index == 0 ? CppReturnType{}
                      : CppReturnType{index, trailing ? function_scope : std::move(owner_scope),
                                      pointers == 1};
  }

  void cpp_record_field(TSNode node, TSNode declarator, TSNode name, const Nodes &ancestors,
                        const Names &scope) {
    if (type(syntax::parent(ancestors)) != "field_declaration_list" ||
        cpp_unsupported_definition(ancestors) || ts_node_has_error(node) || c_static(node) ||
        ts_node_is_missing(name)) {
      return;
    }
    const auto parts = c_declarator(declarator);
    const auto pointers = std::count_if(parts.begin(), parts.end(), [](TSNode part) {
      return type(part) == "pointer_declarator";
    });
    if (pointers > 1 || !std::all_of(parts.begin(), parts.end(), [](TSNode part) {
          return is_one_of(type(part), {"field_identifier", "pointer_declarator",
                                       "reference_declarator", "parenthesized_declarator"});
        })) {
      return;
    }
    auto receiver = cpp_receiver_type(node, {}, false);
    if (!receiver.empty()) {
      file_->cpp_fields.push_back({join(scope, scope.size()), std::string(text(name)),
                                   std::move(receiver), pointers == 1, cpp_file_local(ancestors)});
    }
  }

  auto cpp_value_initialization(TSNode declarator, const CppBindings &bindings) const -> bool {
    if (type(declarator) != "function_declarator" ||
        type(field(declarator, "declarator")) != "identifier") {
      return false;
    }
    const auto arguments = named_children(field(declarator, "parameters"));
    // Tree-sitter can read "Widget w(value)" as a prototype. A bare argument
    // that names a visible local value distinguishes this from a declaration.
    return !arguments.empty() &&
           std::all_of(arguments.begin(), arguments.end(), [&](TSNode argument) {
             const auto value = field(argument, "type");
             const auto parts = named_children(argument);
             return type(argument) == "parameter_declaration" && parts.size() == 1 &&
                    type(value) == "type_identifier" &&
                    visible_cpp_receiver(bindings, text(value), start(value)) != nullptr;
           });
  }

  auto cpp_factory_initializer(TSNode value, const CppBindings &bindings, bool using_directive) const
      -> std::optional<CallSite> {
    while (type(value) == "parenthesized_expression") {
      value = first_named(value);
    }
    const auto callee = field(value, "function");
    if (using_directive &&
        (type(callee) != "qualified_identifier" || !ts_node_is_null(field(callee, "scope")))) {
      return std::nullopt;
    }
    const auto name = plain_target(callee);
    if (!ts_node_is_null(name) &&
        visible_cpp_receiver(bindings, text(name), start(name), true) != nullptr) {
      return std::nullopt;
    }
    return result_call(value);
  }

  void cpp_ambiguous_factory_shadow(TSNode call, TSNode callee, const Nodes &ancestors,
                                    CppBindings &bindings) const {
    // Tree-sitter can parse "Type (*name)() = target;" as a call on
    // "Type(*name)". Keep the written calls, but avoid inferring through a
    // possibly shadowed name inside the surrounding lexical scope.
    auto statement = syntax::parent(ancestors);
    if (type(statement) == "assignment_expression" &&
        type(field(statement, "operator")) == "=" && ts_node_eq(field(statement, "left"), call)) {
      statement = ts_node_parent(statement);
    }
    if (type(statement) != "expression_statement" ||
        !named_children(field(call, "arguments")).empty()) {
      return;
    }
    const auto arguments = named_children(field(callee, "arguments"));
    if (arguments.size() != 1 || type(arguments.front()) != "pointer_expression") {
      return;
    }
    const auto name = field(arguments.front(), "argument");
    const auto scope = lexical_scope(ancestors);
    if (type(name) == "identifier" && !ts_node_is_missing(name) && scope != 0) {
      bindings[text(name)].push_back(
          {end(name), scope, {}, false, std::nullopt, false, true});
    }
  }

  void cpp_bind(TSNode declaration, ByteOffset scope_end, CppBindings &bindings,
                const CppTypeShadows &shadows, bool local, bool conditional,
                ByteOffset visible_from = 0) const {
    if (scope_end == 0) {
      return;
    }
    bool imported_type = false;
    const auto owner =
        conditional ? std::string{} : cpp_receiver_type(declaration, shadows, true, &imported_type);
    const auto declared = field(declaration, "type");
    const auto directive = shadows.find(cpp_using_directive);
    const bool using_directive = directive != shadows.end() && start(declared) < directive->second;
    const bool deduced = local && !conditional && type(declared) == "placeholder_type_specifier" &&
                         text(declared) == "auto";
    for (const auto declarator : fields(declaration, "declarator")) {
      const bool direct_init = local && cpp_value_initialization(declarator, bindings);
      if (local && !direct_init && c_declares_function(declarator)) {
        for (const auto binding : c_bindings(declarator)) {
          bindings[text(binding)].push_back({end(declarator), scope_end, {}, false});
        }
        continue;
      }
      const auto parts = c_declarator(declarator);
      const auto pointers = std::count_if(parts.begin(), parts.end(), [](TSNode part) {
        return type(part) == "pointer_declarator";
      });
      const bool simple = direct_init || (pointers <= 1 &&
          std::all_of(parts.begin(), parts.end(), [](TSNode part) {
            return is_one_of(type(part), {"init_declarator", "identifier", "pointer_declarator",
                                          "reference_declarator", "parenthesized_declarator"});
          }));
      const auto initializer = deduced && simple && type(declarator) == "init_declarator"
                                   ? cpp_factory_initializer(field(declarator, "value"), bindings,
                                                             using_directive)
                                   : std::nullopt;
      for (const auto name : c_bindings(declarator)) {
        if (ts_node_is_missing(name)) {
          continue;
        }
        const auto declared_at = direct_init ? end(field(declarator, "declarator"))
                                            : end(prefer(field(declarator, "declarator"), declarator));
        bindings[text(name)].push_back(
            {std::max(visible_from, declared_at), scope_end, simple ? owner : std::string{},
             pointers == 1, initializer, imported_type});
      }
    }
  }

  void cpp_local_bindings(TSNode node, const Nodes &ancestors, CppBindings &bindings,
                          CppTypeShadows &shadows) const {
    const auto kind = type(node);
    if (kind == "declaration" || kind == "for_range_loop" || kind == "catch_clause") {
      const bool conditional = std::any_of(ancestors.begin(), ancestors.end(), [](TSNode parent) {
        return type(parent).compare(0, 8, "preproc_") == 0;
      });
      if (kind == "declaration") {
        cpp_bind(node, cpp_declaration_end(node, ancestors), bindings, shadows, true, conditional);
      } else if (const auto body = field(node, "body"); !ts_node_is_null(body)) {
        if (kind == "for_range_loop") {
          cpp_bind(node, end(body), bindings, shadows, false, conditional, start(body));
        } else {
          for (const auto parameter : named_children(field(node, "parameters"))) {
            cpp_bind(parameter, end(body), bindings, shadows, false, conditional, start(body));
          }
        }
      }
    } else if (is_one_of(kind, {"alias_declaration", "namespace_alias_definition",
                                "type_definition", "using_declaration", "enum_specifier"}) ||
               is_class(kind)) {
      const auto scope = cpp_declaration_end(node, ancestors);
      auto aliases = fields(node, kind == "type_definition" ? "declarator" : "name");
      if (kind == "using_declaration" && cpp_has_child(node, "namespace")) {
        auto &active_end = shadows[cpp_using_directive];
        active_end = std::max(active_end, scope);
      } else if (kind == "using_declaration") {
        auto imported = first_named(node);
        if (type(imported) == "qualified_identifier") {
          while (type(imported) == "qualified_identifier") {
            imported = field(imported, "name");
          }
          aliases.push_back(imported);
        }
      }
      for (const auto alias : aliases) {
        auto &active_end = shadows[text(alias)];
        active_end = std::max(active_end, scope);
      }
    }
  }

  void cpp_call_name(Call &call, TSNode callee, const CppBindings &bindings,
                     const CppTypeShadows &shadows, const Names &target,
                     const Function &function, bool typed, bool member_syntax) const {
    if (call.supported) {
      if (!target.empty() && !target.front().empty()) {
        const auto local = shadows.find(target.front());
        if (local != shadows.end() && start(callee) < local->second) {
          call.supported = false;
          return;
        }
        if (target.size() > 1) {
          const auto imported = cpp_usings_.lookup(target.front(), start(callee));
          if (imported || imported.ambiguous) {
            call.supported = false;
            return;
          }
        }
      }
      if (target.size() == 1) {
        if (visible_cpp_receiver(bindings, target.front(), start(callee)) != nullptr) {
          call.supported = false;
          return;
        }
        const auto imported = cpp_usings_.lookup(target.front(), start(callee));
        if (imported.ambiguous) {
          call.supported = false;
          return;
        }
        if (imported) {
          call.cpp_name = intern_cpp_name(file_->cpp_call_names, imported.qualified());
          return;
        }
      }
      call.cpp_name =
          intern_cpp_name(file_->cpp_call_names, cpp_template_call_name(callee, source_));
      return;
    }
    const auto member = field(callee, "field");
    if (!typed || type(callee) != "field_expression" || type(member) != "field_identifier" ||
        ts_node_has_error(callee)) {
      return;
    }
    const auto op = type(field(callee, "operator"));
    if (op != "." && op != "->") {
      return;
    }
    auto receiver = field(callee, "argument");
    while (type(receiver) == "parenthesized_expression") {
      receiver = first_named(receiver);
    }
    std::string_view owner;
    if (type(receiver) == "this" && op == "->" && !function.static_member) {
      owner = "this";
    } else if (type(receiver) == "identifier") {
      const auto *binding = visible_cpp_receiver(bindings, text(receiver), start(receiver));
      if (binding != nullptr) {
        if (binding->initializer && (!binding->pointer || op == "->") &&
            visible_cpp_receiver(bindings, text(receiver), start(receiver), true) == binding) {
          call.cpp_receiver_initializer = binding->initializer;
          call.cpp_receiver_pointer = op == "->";
          call.cpp_name = intern_cpp_name(file_->cpp_call_names, text(member));
          return;
        }
        if (binding->pointer == (op == "->")) {
          owner = binding->owner;
        }
      }
    }
    if (!owner.empty()) {
      call.receiver = intern_cpp_name(file_->receiver_types, owner);
      call.cpp_name = intern_cpp_name(file_->cpp_call_names, text(member));
      return;
    }
    if (type(receiver) == "field_expression" || member_syntax) {
      cpp_field_call(call, receiver, member, bindings, shadows, op == "->", member_syntax);
    }
  }

  void cpp_field_call(Call &call, TSNode receiver, TSNode member, const CppBindings &bindings,
                      const CppTypeShadows &shadows, bool pointer, bool member_syntax) const {
    CppFieldReceiver path;
    path.pointer = pointer;
    while (type(receiver) == "field_expression") {
      const auto name = field(receiver, "field");
      const auto op = type(field(receiver, "operator"));
      if (type(name) != "field_identifier" || (op != "." && op != "->")) {
        return;
      }
      path.fields.push_back({std::string(text(name)), op == "->"});
      receiver = field(receiver, "argument");
      while (type(receiver) == "parenthesized_expression") {
        receiver = first_named(receiver);
      }
    }
    if (type(receiver) == "this") {
      if (!member_syntax || path.fields.empty() || !path.fields.back().pointer) {
        return;
      }
      path.type = "this";
    } else if (type(receiver) == "identifier") {
      const auto name = text(receiver);
      const auto *binding = visible_cpp_receiver(bindings, name, start(receiver), true);
      if (binding == nullptr) {
        const auto shadow = shadows.find(name);
        if (!member_syntax || (shadow != shadows.end() && start(receiver) < shadow->second)) {
          return;
        }
        path.type = "this";
        path.fields.push_back({std::string(name), true});
      } else {
        if (path.fields.empty() || binding->owner.empty() || binding->imported_type ||
            path.fields.back().pointer != binding->pointer) {
          return;
        }
        path.type = binding->owner;
      }
    } else {
      return;
    }
    std::reverse(path.fields.begin(), path.fields.end());
    file_->cpp_field_receivers.push_back(std::move(path));
    call.cpp_field_receiver = static_cast<std::uint32_t>(file_->cpp_field_receivers.size());
    call.cpp_name = intern_cpp_name(file_->cpp_call_names, text(member));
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

  void c_assignments(TSNode node, std::string_view kind, Function &function, const Nodes &ancestors,
                     std::vector<Assignment> &shadows) const {
    if (kind == "declaration") {
      const auto scope = lexical_scope(ancestors);
      for (const auto declarator : fields(node, "declarator")) {
        const bool initialized = type(declarator) == "init_declarator";
        if (!initialized && c_declares_function(declarator)) {
          continue;
        }
        const auto value = prefer(field(declarator, "value"), field(node, "value"));
        const auto offset =
            ts_node_is_null(value) ? end(declarator) : std::max(end(declarator), end(value));
        for (const auto binding : c_bindings(declarator)) {
          const auto parent = syntax::parent_below(declarator, binding);
          if (!function.parameters.empty() && scope != 0) {
            const auto visible_from = initialized ? end(field(declarator, "declarator"))
                                                  : end(declarator);
            shadows.push_back({std::string(text(binding)), {}, visible_from, scope});
          }
          const auto initializer = type(parent) == "structured_binding_declarator" ? TSNode{} : value;
          assign(function, binding, initializer, offset, node, ancestors, scope);
        }
      }
    } else if (is_one_of(kind, {"for_range_loop", "catch_clause"})) {
      const auto body = field(node, "body");
      if (ts_node_is_null(body)) {
        return;
      }
      auto declarators = fields(node, "declarator");
      if (kind == "catch_clause") {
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

  void rust_assignments(TSNode node, std::string_view kind, Function &function,
                        const Nodes &ancestors) const {
    const auto pattern = field(node, "pattern");
    if (ts_node_is_null(pattern)) {
      return;
    }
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

  void go_assignments(TSNode node, std::string_view kind, Function &function, const Nodes &ancestors,
                      ByteOffset body_end) const {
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

  void assignments(TSNode node, std::string_view kind, Function &function, const Nodes &ancestors,
                   std::vector<Assignment> &shadows, ByteOffset body_end, bool is_c_family) const {
    if (is_one_of(kind, {"assignment_expression", "compound_assignment_expr"})) {
      const auto op = type(field(node, "operator"));
      assign(function, plain_target(field(node, "left")), field(node, "right"), end(node),
             node, ancestors, 0, !op.empty() && op != "=");
    } else if (is_c_family) {
      c_assignments(node, kind, function, ancestors, shadows);
    } else if (file_->language == "rust") {
      rust_assignments(node, kind, function, ancestors);
    } else {
      go_assignments(node, kind, function, ancestors, body_end);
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
              site.identifiers.append(text(name));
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

  void gather_body(TSNode node, Function &function, const Names &scope, TSNode formals,
                   bool cpp_unproven, bool member_syntax) const {
    std::vector<std::pair<ByteOffset, Names>> sites;
    std::vector<Assignment> shadows;
    CppBindings receiver_bindings;
    CppTypeShadows receiver_shadows;
    const bool is_c_family = c_family();
    const bool is_cpp = cpp();
    const bool typed_cpp = is_cpp && !cpp_unproven;
    if (typed_cpp) {
      for (const auto parameter : named_children(formals)) {
        cpp_bind(parameter, end(node), receiver_bindings, receiver_shadows, false, false);
      }
    }
    const auto body = field(node, "body");
    const auto body_end = ts_node_is_null(body) ? 0 : end(body);
    const auto body_roots = roots(node);
    for (const auto root : body_roots) {
      std::optional<std::pair<std::size_t, TSNode>> enclosing_class;
      syntax::walk(root, [&](TSNode child, const Nodes &ancestors) {
        const auto kind = type(child);
        if (is_definition(kind) || is_anonymous_function(kind) || kind == "macro_invocation") {
          return false;
        }
        // Typed receivers are only tracked outside local class bodies.
        if (enclosing_class &&
            (ancestors.size() <= enclosing_class->first ||
             !ts_node_eq(ancestors[enclosing_class->first], enclosing_class->second))) {
          enclosing_class.reset();
        }
        const bool typed = typed_cpp && !enclosing_class;
        if (typed) {
          const bool local_class = is_class(kind);
          if (local_class || is_one_of(kind, {"declaration", "for_range_loop", "catch_clause",
                                              "alias_declaration", "namespace_alias_definition",
                                              "type_definition", "using_declaration",
                                              "enum_specifier"})) {
            cpp_local_bindings(child, ancestors, receiver_bindings, receiver_shadows);
          }
          if (local_class) {
            enclosing_class.emplace(ancestors.size(), child);
          }
        }
        if (kind == "call_expression") {
          const auto callee = field(child, "function");
          const auto list = field(child, "arguments");
          if (typed && type(callee) == "call_expression") {
            cpp_ambiguous_factory_shadow(child, callee, ancestors, receiver_bindings);
          }
          if (!ts_node_is_null(callee) && !ts_node_is_missing(callee) && !ts_node_is_null(list)) {
            auto target = path(callee);
            auto site = call(child, callee, list, ancestors, target);
            if (is_cpp) {
              cpp_call_name(site, callee, receiver_bindings, receiver_shadows, target, function,
                            typed, member_syntax);
            }
            function.calls.push_back(std::move(site));
            sites.emplace_back(start(callee), std::move(target));
          }
        }
        assignments(child, kind, function, ancestors, shadows, body_end, is_c_family);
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
      // A selector can denote a package only after ruling out local bindings.
      // Keep the source spelling in callee, and the unique import path separately.
      auto &site = function.calls[index];
      if (file_->language == "go" && site.supported && target.size() == 2) {
        bool imported = false;
        for (const auto &item : file_->imports) {
          if (item.local != target.front()) {
            continue;
          }
          if (imported) {
            site.import_path.clear(); // Let the resolver report the ambiguous import.
            break;
          }
          site.import_path = item.module;
          imported = true;
        }
        site.supported = imported;
      }
    }
  }
};

} // namespace

void extract_compiled(SourceFile &file, TSNode root, std::string_view source) {
  Extractor(file, source).extract(root);
}

} // namespace sq
