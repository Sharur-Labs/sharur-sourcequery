#include "java.hpp"
#include "cancellation.hpp"
#include "extract.hpp"
#include "uses.hpp"

#include <unordered_map>
#include <unordered_set>

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;
using Nodes = std::vector<TSNode>;

ByteOffset start(TSNode node) { return ts_node_start_byte(node); }
ByteOffset end(TSNode node) { return ts_node_end_byte(node); }
int line(TSNode node) { return static_cast<int>(ts_node_start_point(node).row) + 1; }
int column(TSNode node) { return static_cast<int>(ts_node_start_point(node).column) + 1; }

bool identifier(TSNode node) { return kind(node) == "identifier" && !ts_node_is_missing(node); }

bool type_declaration(TSNode node) {
  return among(node, {"class_declaration", "interface_declaration", "enum_declaration",
                      "record_declaration", "annotation_type_declaration"});
}

bool definition(TSNode node) {
  return among(
      node, {"method_declaration", "constructor_declaration", "compact_constructor_declaration"});
}

bool call_expression(TSNode node) {
  return among(
      node, {"method_invocation", "object_creation_expression", "explicit_constructor_invocation"});
}

bool comment(TSNode node) { return among(node, {"line_comment", "block_comment"}); }

template <typename Visitor> void named_children(TSNode node, Visitor visit) {
  if (ts_node_is_null(node)) {
    return;
  }
  syntax::Cursor cursor(node);
  for (bool ok = cursor.first_child(); ok; ok = cursor.next_sibling()) {
    const auto item = cursor.node();
    if (ts_node_is_named(item) && !comment(item)) {
      visit(item);
    }
  }
}

TSNode first_named(TSNode node) {
  TSNode first{};
  named_children(node, [&](TSNode item) {
    if (ts_node_is_null(first)) {
      first = item;
    }
  });
  return first;
}

bool token(TSNode node, std::string_view spelling) {
  if (ts_node_is_null(node)) {
    return false;
  }
  for (uint32_t index = 0; index < ts_node_child_count(node); ++index) {
    if (kind(ts_node_child(node, index)) == spelling) {
      return true;
    }
  }
  return false;
}

TSNode unwrap(TSNode value) {
  while (kind(value) == "parenthesized_expression") {
    value = first_named(value);
  }
  return value;
}

std::optional<CallSite> result_call(TSNode value) {
  value = unwrap(value);
  if (!call_expression(value) || ts_node_has_error(value)) {
    return std::nullopt;
  }
  return CallSite{start(value), end(value)};
}

ByteOffset lexical_end(const Nodes &ancestors) {
  for (auto parent = ancestors.rbegin(); parent != ancestors.rend(); ++parent) {
    if (among(*parent, {"block", "constructor_body", "for_statement", "switch_block"})) {
      return end(*parent);
    }
  }
  return 0;
}

std::string qualify(std::string_view prefix, std::string_view name, std::string_view separator) {
  if (prefix.empty()) {
    return std::string(name);
  }
  return std::string(prefix) + std::string(separator) + std::string(name);
}

std::string type_name(std::string_view package, std::string_view scope) {
  auto name = qualify(package, scope, ".");
  for (auto at = name.find("::"); at != std::string::npos; at = name.find("::", at + 1)) {
    name.replace(at, 2, ".");
  }
  return name;
}

using ShadowScopes = std::unordered_map<std::string_view, std::vector<CallSite>>;
using FieldNames = std::unordered_set<std::string_view>;

class Extractor {
public:
  Extractor(SourceFile &file, std::string_view source) : file_(&file), source_(source) {}

  void extract(TSNode root) {
    named_children(root, [&](TSNode node) {
      if (kind(node) == "package_declaration") {
        file_->package = dotted_name(node);
      } else if (kind(node) == "import_declaration" && !token(node, "asterisk")) {
        auto name = dotted_name(node);
        const auto dot = name.rfind('.');
        if (dot != std::string::npos) {
          auto local = name.substr(dot + 1);
          if (token(node, "static")) {
            file_->imports.push_back({local, name.substr(0, dot), local});
          } else {
            file_->imports.push_back({std::move(local), std::move(name), {}});
          }
        }
      }
    });
    syntax::walk(root, [&](TSNode node, const Nodes &ancestors) {
      if (definition(node)) {
        extract_definition(node, ancestors);
      }
      return true;
    });
  }

private:
  SourceFile *file_;
  std::string_view source_;
  std::unordered_map<ByteOffset, FieldNames> fields_;

  [[nodiscard]] std::string_view text(TSNode node) const {
    return ts_node_is_null(node) ? std::string_view{}
                                 : source_.substr(start(node), end(node) - start(node));
  }

  [[nodiscard]] std::string dotted_name(TSNode declaration) const {
    std::string name;
    syntax::walk(declaration, [&](TSNode node, const Nodes &) {
      if (identifier(node)) {
        if (!name.empty()) {
          name += '.';
        }
        name += text(node);
      }
      return among(node, {"scoped_identifier", "package_declaration", "import_declaration"});
    });
    return name;
  }

  [[nodiscard]] Names references(TSNode value) const {
    Names result;
    std::unordered_set<std::string_view> seen;
    syntax::walk(value, [&](TSNode node, const Nodes &ancestors) {
      if (identifier(node)) {
        const auto parent = syntax::parent(ancestors);
        if (!ts_node_eq(node, child(parent, "field")) && !ts_node_eq(node, child(parent, "name")) &&
            seen.insert(text(node)).second) {
          result.emplace_back(text(node));
        }
      }
      return !call_expression(node) &&
             !among(node, {"lambda_expression", "method_reference", "class_body", "annotation",
                           "marker_annotation", "type_arguments"});
    });
    return result;
  }

  [[nodiscard]] const FieldNames &fields(TSNode owner) {
    const auto [entry, added] = fields_.try_emplace(start(owner));
    if (added) {
      auto &names = entry->second;
      const auto body = child(owner, "body");
      const auto collect = [&](TSNode member) {
        if (among(member, {"field_declaration", "constant_declaration"})) {
          named_children(member, [&](TSNode declarator) {
            if (kind(declarator) == "variable_declarator") {
              names.insert(text(child(declarator, "name")));
            }
          });
        } else if (kind(member) == "enum_constant") {
          names.insert(text(child(member, "name")));
        }
      };
      named_children(body, [&](TSNode member) {
        if (kind(member) == "enum_body_declarations") {
          named_children(member, collect);
        } else {
          collect(member);
        }
      });
      named_children(child(owner, "parameters"),
                     [&](TSNode parameter) { names.insert(text(parameter_name(parameter))); });
    }
    return entry->second;
  }

  [[nodiscard]] static TSNode parameter_name(TSNode parameter) {
    if (kind(parameter) == "formal_parameter") {
      return child(parameter, "name");
    }
    TSNode name{};
    if (kind(parameter) == "spread_parameter") {
      named_children(parameter, [&](TSNode declarator) {
        if (kind(declarator) == "variable_declarator") {
          name = child(declarator, "name");
        }
      });
    }
    return name;
  }

  void parameters(TSNode list, Function &function) const {
    int position = 0;
    named_children(list, [&](TSNode parameter) {
      const auto name = parameter_name(parameter);
      if (ts_node_is_null(name)) {
        return;
      }
      ++position;
      if (identifier(name)) {
        const auto binding = kind(parameter) == "spread_parameter"
                                 ? BindingKind::variadic_positional
                                 : BindingKind::positional;
        function.parameters.push_back(
            {std::string(text(name)), position, line(name), column(name), binding});
      }
    });
  }

  [[nodiscard]] std::string_view receiver_root(TSNode node) const {
    while (kind(node) == "field_access" && !token(node, "super")) {
      node = child(node, "object");
    }
    return among(node, {"identifier", "this"}) ? text(node) : std::string_view{};
  }

  [[nodiscard]] Call call(TSNode node, const Nodes &ancestors, bool owned) const {
    const auto method = kind(node) == "method_invocation";
    auto name = child(node, "name");
    if (!method) {
      name = child(node, kind(node) == "object_creation_expression" ? "type" : "constructor");
    }
    Call result{std::string(source_.substr(start(node), end(name) - start(node))),
                line(node),
                column(node),
                {}};
    result.offset = start(node);
    result.end_offset = end(node);
    result.branches = lifecycle_syntax::branches(node, ancestors);
    const auto receiver = child(node, "object");
    result.supported = owned && method && !token(node, "super") &&
                       (ts_node_is_null(receiver) || !receiver_root(receiver).empty());
    named_children(child(node, "arguments"), [&](TSNode argument) {
      if (!ts_node_is_missing(argument)) {
        result.arguments.push_back({std::string(text(argument)),
                                    static_cast<int>(result.arguments.size()) + 1, line(argument),
                                    column(argument), start(argument), references(argument)});
      }
    });
    return result;
  }

  void assign(Function &function, TSNode node, TSNode name, TSNode value, const Nodes &ancestors,
              ByteOffset offset, ByteOffset scope_end, bool compound = false) const {
    if (!identifier(name)) {
      return;
    }
    auto identifiers = references(value);
    const auto spelling = text(name);
    if (compound &&
        std::find(identifiers.begin(), identifiers.end(), spelling) == identifiers.end()) {
      identifiers.insert(identifiers.begin(), std::string(spelling));
    }
    function.assignments.push_back({std::string(spelling), std::move(identifiers), offset,
                                    scope_end, line(name), column(name),
                                    compound ? std::nullopt : result_call(value),
                                    lifecycle_syntax::branches(node, ancestors)});
  }

  void gather_returns(TSNode statement, Function &function, const Nodes &ancestors) const {
    lifecycle_syntax::returned_expressions(first_named(statement), [&](TSNode value) {
      const auto expression = ts_node_is_null(value) ? statement : value;
      function.returns.push_back(
          {line(statement), column(statement), start(expression), references(value),
           result_call(value), lifecycle_syntax::branches_below(statement, expression, ancestors),
           end(expression)});
    });
  }

  [[nodiscard]] static bool parameter_read(TSNode node, const Nodes &ancestors, bool target) {
    const auto parent = syntax::parent(ancestors);
    if ((target && kind(parent) != "assignment_expression") ||
        (kind(parent) == "assignment_expression" && ts_node_eq(node, child(parent, "left")) &&
         kind(child(parent, "operator")) == "=")) {
      return false;
    }
    if (kind(parent) == "method_reference" && !ts_node_eq(node, first_named(parent))) {
      return false;
    }
    return !ts_node_eq(node, child(parent, "name")) && !ts_node_eq(node, child(parent, "type")) &&
           !ts_node_eq(node, child(parent, "field")) &&
           !among(parent, {"break_statement", "continue_statement", "labeled_statement"});
  }

  void gather(TSNode body, Function &function, const Nodes &owners, bool owned) {
    ShadowScopes shadows;
    for (const auto &parameter : function.parameters) {
      shadows[parameter.name].push_back({start(body), end(body)});
    }
    std::vector<std::string_view> receivers;
    const auto declare = [&](TSNode node, TSNode name, TSNode value, const Nodes &ancestors,
                             ByteOffset offset, ByteOffset scope_end) {
      if (identifier(name)) {
        shadows[text(name)].push_back({offset, scope_end});
        assign(function, node, name, value, ancestors, offset, scope_end);
      }
    };
    syntax::walk(body, [&](TSNode node, const Nodes &ancestors) {
      if (definition(node) || type_declaration(node) ||
          among(node, {"class_body", "lambda_expression"})) {
        return false;
      }
      const auto type = kind(node);
      if (call_expression(node) && !ts_node_has_error(node)) {
        function.calls.push_back(call(node, ancestors, owned));
        receivers.push_back(receiver_root(child(node, "object")));
      } else if (type == "variable_declarator" &&
                 kind(syntax::parent(ancestors)) == "local_variable_declaration") {
        declare(node, child(node, "name"), child(node, "value"), ancestors, end(node),
                lexical_end(ancestors));
      } else if (type == "assignment_expression") {
        assign(function, node, child(node, "left"), child(node, "right"), ancestors, end(node), 0,
               kind(child(node, "operator")) != "=");
      } else if (type == "enhanced_for_statement") {
        const auto loop = child(node, "body");
        declare(node, child(node, "name"), child(node, "value"), ancestors, start(loop), end(loop));
      } else if (type == "catch_formal_parameter") {
        const auto handler = child(syntax::parent(ancestors), "body");
        declare(node, child(node, "name"), {}, ancestors, start(handler), end(handler));
      } else if (type == "resource") {
        const auto block =
            ancestors.size() < 2 ? TSNode{} : child(ancestors[ancestors.size() - 2], "body");
        declare(node, child(node, "name"), child(node, "value"), ancestors, end(node), end(block));
      } else if (type == "return_statement") {
        gather_returns(node, function, ancestors);
      }
      return true;
    });
    if (!function.parameters.empty()) {
      ParameterReferences references(function, source_);
      syntax::walk(body, [&](TSNode node, const Nodes &ancestors) {
        if (identifier(node)) {
          references.add(node, [&](std::string_view /*name*/, bool target) {
            return parameter_read(node, ancestors, target);
          });
        }
        return !definition(node) && !type_declaration(node) &&
               !among(node, {"class_body", "lambda_expression", "type_arguments", "annotation",
                             "marker_annotation"});
      });
      references.resolve(function, {});
    }
    for (std::size_t index = 0; index < receivers.size(); ++index) {
      auto &call = function.calls[index];
      const auto receiver = receivers[index];
      if (!call.supported || receiver.empty() || receiver == "this") {
        continue;
      }
      const auto shadow = shadows.find(receiver);
      const bool local =
          shadow != shadows.end() &&
          std::any_of(shadow->second.begin(), shadow->second.end(), [&](CallSite scope) {
            return scope.offset <= call.offset && call.offset < scope.end_offset;
          });
      call.supported = !local && std::none_of(owners.begin(), owners.end(), [&](TSNode owner) {
        return fields(owner).count(receiver) != 0;
      });
    }
  }

  void extract_definition(TSNode node, const Nodes &ancestors) {
    const auto name = child(node, "name");
    if (!identifier(name)) {
      return;
    }
    Function function{};
    function.name = text(name);
    function.line = line(node);
    function.column = column(node);
    function.end_line = static_cast<int>(ts_node_end_point(node).row) + 1;
    Nodes owners;
    bool owned = true;
    for (const auto parent : ancestors) {
      if (type_declaration(parent)) {
        owners.push_back(parent);
        function.scope = qualify(function.scope, text(child(parent, "name")), "::");
      } else if (definition(parent) || call_expression(parent) ||
                 among(parent, {"block", "static_initializer", "enum_constant"})) {
        owned = false;
      }
    }
    owned = owned && !owners.empty() && !function.scope.empty();
    function.eligible = owned && kind(node) == "method_declaration";
    named_children(node, [&](TSNode item) {
      if (kind(item) == "modifiers") {
        function.static_member = token(item, "static");
        function.file_local = token(item, "private");
      }
    });
    const auto parameter_list = kind(node) == "compact_constructor_declaration" && !owners.empty()
                                    ? child(owners.back(), "parameters")
                                    : child(node, "parameters");
    parameters(parameter_list, function);
    const auto body = child(node, "body");
    if (!ts_node_is_null(body)) {
      gather(body, function, owners, owned);
    }
    file_->functions.push_back(std::move(function));
  }
};
} // namespace

void extract_java(SourceFile &file, TSNode root, std::string_view source) {
  Extractor(file, source).extract(root);
}

JavaResolver::JavaResolver(const std::vector<SourceFile> &files,
                           const std::function<bool()> &cancelled) {
  for (const auto &file : files) {
    detail::check_cancelled(cancelled);
    if (file.language != "java") {
      continue;
    }
    for (const auto &function : file.functions) {
      detail::check_cancelled(cancelled);
      if (function.eligible) {
        types_[type_name(file.package, function.scope)][&file][function.name].push_back(&function);
      }
    }
  }
}

CallResolution JavaResolver::match(const Methods &methods, std::string_view name, std::size_t arity,
                                   bool static_only, bool same_file) {
  const auto entries = methods.find(name);
  if (entries == methods.end()) {
    return {};
  }
  const Function *target = nullptr;
  for (const auto *function : entries->second) {
    const auto count = function->parameters.empty()
                           ? 0
                           : static_cast<std::size_t>(function->parameters.back().position);
    const bool variadic =
        count != 0 && function->parameters.back().kind == BindingKind::variadic_positional;
    const bool accepts_arity = variadic ? arity >= count - 1 : arity == count;
    if (!accepts_arity || (static_only && !function->static_member) ||
        (function->file_local && !same_file)) {
      continue;
    }
    if (target != nullptr) {
      return {nullptr, "ambiguous"};
    }
    target = function;
  }
  return target == nullptr ? CallResolution{} : CallResolution{target, "resolved"};
}

CallResolution JavaResolver::static_match(const Declarations &types, const SourceFile &source,
                                          std::string_view name, std::size_t arity) {
  const auto own = types.find(&source);
  if (own != types.end()) {
    return match(own->second, name, arity, true, true);
  }
  if (types.size() != 1) {
    return {nullptr, "ambiguous"};
  }
  return match(types.begin()->second, name, arity, true, false);
}

CallResolution JavaResolver::resolve(const SourceFile &source, const Function &caller,
                                     const Call &call, const Names &names) const {
  const auto arity = call.arguments.size();
  const auto &method = names.back();
  const auto caller_type = type_name(source.package, caller.scope);
  const auto types = types_.find(caller_type);
  const Methods *own = nullptr;
  if (types != types_.end()) {
    const auto declaration = types->second.find(&source);
    if (declaration != types->second.end()) {
      own = &declaration->second;
    }
  }
  if (names.size() == 1) {
    if (own != nullptr && own->count(method) != 0) {
      return match(*own, method, arity, caller.static_member, true);
    }
    const Import *binding = nullptr;
    for (const auto &import : source.imports) {
      if (import.member == method) {
        if (binding != nullptr && binding->module != import.module) {
          return {nullptr, "ambiguous"};
        }
        binding = &import;
      }
    }
    if (binding != nullptr) {
      const auto type = types_.find(binding->module);
      if (type != types_.end()) {
        return static_match(type->second, source, method, arity);
      }
    }
    return {};
  }
  if (names.front() == "this") {
    if (names.size() != 2 || caller.static_member) {
      return {nullptr, "unsupported"};
    }
    return own == nullptr ? CallResolution{} : match(*own, method, arity, false, true);
  }

  return resolve_static(source, caller_type, names, arity);
}

CallResolution JavaResolver::resolve_static(const SourceFile &source, std::string scope,
                                            const Names &names, std::size_t arity) const {
  const auto &method = names.back();
  std::string qualifier;
  for (auto part = names.begin(); part != names.end() - 1; ++part) {
    qualifier = qualify(qualifier, *part, ".");
  }
  while (!scope.empty() && scope != source.package) {
    const auto type = types_.find(qualify(scope, qualifier, "."));
    if (type != types_.end() && type->second.count(&source) != 0) {
      return static_match(type->second, source, method, arity);
    }
    const auto parent = scope.rfind('.');
    if (parent == std::string::npos) {
      break;
    }
    scope.resize(parent);
  }

  std::string imported;
  for (const auto &binding : source.imports) {
    if (binding.member.empty() && binding.local == names.front()) {
      const auto name = binding.module + qualifier.substr(names.front().size());
      if (!imported.empty() && imported != name) {
        return {nullptr, "ambiguous"};
      }
      imported = name;
    }
  }
  if (!imported.empty()) {
    const auto type = types_.find(imported);
    return type == types_.end() ? CallResolution{}
                                : static_match(type->second, source, method, arity);
  }

  const auto package_type = types_.find(type_name(source.package, qualifier));
  const auto qualified_type = names.size() > 2 ? types_.find(qualifier) : types_.end();
  if (package_type != types_.end() && qualified_type != types_.end() &&
      package_type != qualified_type) {
    return {nullptr, "ambiguous"};
  }
  const auto type = package_type == types_.end() ? qualified_type : package_type;
  return type == types_.end() ? CallResolution{}
                              : static_match(type->second, source, method, arity);
}
} // namespace sq
