#include "csharp.hpp"
#include "cancellation.hpp"
#include "extract.hpp"
#include "uses.hpp"

#include <cctype>
#include <cstdint>
#include <set>

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;
using Nodes = std::vector<TSNode>;
using Values = std::set<std::string>;
using TypeBindings = std::map<ByteOffset, Values>;

int line(TSNode node) { return static_cast<int>(ts_node_start_point(node).row) + 1; }
int column(TSNode node) { return static_cast<int>(ts_node_start_point(node).column) + 1; }
ByteOffset start(TSNode node) { return ts_node_start_byte(node); }
ByteOffset end(TSNode node) { return ts_node_end_byte(node); }

bool present(TSNode node) { return !ts_node_is_null(node) && !ts_node_is_missing(node); }
uint32_t named_count(TSNode node) { return present(node) ? ts_node_named_child_count(node) : 0; }

bool declaration(TSNode node) {
  return among(node, {"method_declaration", "constructor_declaration", "local_function_statement"});
}

bool type_declaration(TSNode node) {
  return among(node, {"class_declaration", "struct_declaration", "record_declaration",
                      "interface_declaration"});
}

bool extra(TSNode node) { return ts_node_is_extra(node) || !present(node); }

TSNode expression_child(TSNode node, TSNode excluded = {}) {
  for (uint32_t index = 0; index < named_count(node); ++index) {
    const auto value = ts_node_named_child(node, index);
    if (!extra(value) && !ts_node_eq(value, excluded)) {
      return value;
    }
  }
  return {};
}

std::string_view unescaped(std::string_view name) {
  if (!name.empty() && name.front() == '@') {
    name.remove_prefix(1);
  }
  return name;
}

std::string_view trim(std::string_view value) {
  const auto start = value.find_first_not_of(" \t\n\r");
  return start == std::string_view::npos
             ? std::string_view{}
             : value.substr(start, value.find_last_not_of(" \t\n\r") - start + 1);
}

Names parts(std::string_view value) {
  Names names;
  while (true) {
    const auto dot = value.find('.');
    const auto name = unescaped(trim(value.substr(0, dot)));
    if (name.empty() || !std::all_of(name.begin(), name.end(), [](unsigned char ch) {
          return std::isalnum(ch) != 0 || ch == '_' || ch >= 0x80;
        })) {
      return {};
    }
    names.emplace_back(name);
    if (dot == std::string_view::npos) {
      break;
    }
    value.remove_prefix(dot + 1);
  }
  return names;
}

void join(std::string &scope, const Names &names) {
  for (const auto &name : names) {
    if (!scope.empty()) {
      scope += "::";
    }
    scope += name;
  }
}

bool callable_value(TSNode node) {
  return among(node, {"invocation_expression", "object_creation_expression"});
}

std::optional<CallSite> result_call(TSNode value) {
  while (kind(value) == "parenthesized_expression") {
    value = expression_child(value);
  }
  if (!callable_value(value)) {
    return std::nullopt;
  }
  return CallSite{start(value), end(value)};
}

class Extractor {
public:
  explicit Extractor(std::string_view source) : source_(source) {}

  void extract(SourceFile &file, TSNode root) const {
    std::string file_namespace;
    TypeBindings type_bindings;
    syntax::walk(root, [&](TSNode node, const Nodes &ancestors) {
      if (kind(node) == "file_scoped_namespace_declaration") {
        join(file_namespace, parts(text(child(node, "name"))));
      } else if (type_declaration(node)) {
        type_bindings.emplace(start(node), members(child(node, "body")));
      } else if (declaration(node)) {
        if (auto function = definition(node, ancestors, file_namespace, type_bindings)) {
          file.functions.push_back(std::move(*function));
        }
      }
      return true;
    });
  }

private:
  [[nodiscard]] std::string_view text(TSNode node) const {
    return present(node) ? source_.substr(start(node), end(node) - start(node)) : std::string_view{};
  }

  [[nodiscard]] std::string_view name(TSNode node) const { return unescaped(text(node)); }

  [[nodiscard]] bool has_token(TSNode node, std::string_view spelling) const {
    syntax::Cursor cursor(node);
    for (bool found = cursor.first_child(); found; found = cursor.next_sibling()) {
      const auto item = cursor.node();
      if (kind(item) == spelling || (kind(item) == "modifier" && text(item) == spelling)) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] Values members(TSNode body) const {
    Values result;
    for (uint32_t index = 0; index < named_count(body); ++index) {
      const auto member = ts_node_named_child(body, index);
      if (among(member, {"property_declaration", "event_declaration"})) {
        result.emplace(name(child(member, "name")));
      } else if (among(member, {"field_declaration", "event_field_declaration"})) {
        syntax::walk(member, [&](TSNode node, const Nodes &) {
          if (kind(node) == "variable_declarator") {
            result.emplace(name(child(node, "name")));
          }
          return among(node, {"field_declaration", "event_field_declaration",
                              "variable_declaration"});
        });
      }
    }
    return result;
  }

  [[nodiscard]] std::optional<Function> definition(TSNode node, const Nodes &ancestors,
                                                   std::string scope,
                                                   const TypeBindings &type_bindings) const {
    const auto identifier = child(node, "name");
    const auto body = child(node, "body");
    if (!present(identifier) || !present(body)) {
      return std::nullopt;
    }
    bool has_type = false;
    Values values;
    for (const auto ancestor : ancestors) {
      if (kind(ancestor) == "namespace_declaration") {
        join(scope, parts(text(child(ancestor, "name"))));
      } else if (type_declaration(ancestor)) {
        join(scope, {std::string(name(child(ancestor, "name")))});
        has_type = true;
        const auto &members = type_bindings.at(start(ancestor));
        values.insert(members.begin(), members.end());
      }
    }
    Function function;
    function.name = name(identifier);
    function.line = line(node);
    function.column = column(node);
    function.end_line = static_cast<int>(ts_node_end_point(node).row) + 1;
    function.scope = std::move(scope);
    function.static_member = has_token(node, "static");
    function.file_local = kind(node) == "local_function_statement";
    function.eligible =
        has_type && !function.file_local && !has_token(node, "virtual") &&
        !has_token(node, "override") && !has_token(node, "explicit_interface_specifier") &&
        !present(child(node, "type_parameters"));
    parameters(function, child(node, "parameters"));
    collect(function, body, std::move(values));
    return function;
  }

  void parameters(Function &function, TSNode list) const {
    syntax::Cursor cursor(list);
    int position = 0;
    for (bool found = cursor.first_child(); found; found = cursor.next_sibling()) {
      const auto item = cursor.node();
      const bool variadic = cursor.field_name() == "name";
      const auto identifier = variadic ? item : child(item, "name");
      if (present(identifier)) {
        function.parameters.push_back(
            {std::string(name(identifier)), ++position, line(identifier), column(identifier),
             variadic ? BindingKind::variadic_positional : BindingKind::positional});
      }
    }
  }

  [[nodiscard]] Names identifiers(TSNode value) const {
    Names names;
    std::set<std::string_view> seen;
    syntax::walk(value, [&](TSNode node, const Nodes &ancestors) {
      if (callable_value(node) ||
          among(node, {"lambda_expression", "anonymous_method_expression", "declaration_expression",
                       "generic_name", "type_argument_list"})) {
        return false;
      }
      if (kind(node) == "identifier") {
        const auto parent = syntax::parent(ancestors);
        if (ts_node_eq(node, child(parent, "name")) ||
            ts_node_eq(node, child(parent, "function")) ||
            ts_node_eq(node, child(parent, "type"))) {
          return false;
        }
        const auto spelling = name(node);
        if (!spelling.empty() && seen.insert(spelling).second) {
          names.emplace_back(spelling);
        }
      }
      return true;
    });
    return names;
  }

  // Keep the spelling of direct enum arguments, including any namespace.
  // Do not borrow an enum from a nested invocation or from string contents.
  [[nodiscard]] std::string_view string_comparison(TSNode value) const {
    while (kind(value) == "parenthesized_expression") {
      value = expression_child(value);
    }
    if (kind(value) != "member_access_expression" || kind(child(value, "name")) != "identifier") {
      return {};
    }
    auto type = child(value, "expression");
    if (among(type, {"member_access_expression", "qualified_name", "alias_qualified_name"})) {
      type = child(type, "name");
    }
    return name(type) == "StringComparison" ? text(value) : std::string_view{};
  }

  void collect_call(Function &function, TSNode node, const Nodes &ancestors,
                    const Values &values) const {
    const bool constructor = kind(node) == "object_creation_expression";
    const auto callee = child(node, constructor ? "type" : "function");
    if (!present(callee)) {
      return;
    }
    const auto spelling =
        constructor ? source_.substr(start(node), end(callee) - start(node)) : text(callee);
    Call call{std::string(spelling), line(node), column(node), {}};
    call.offset = start(node);
    call.end_offset = end(node);
    call.branches = lifecycle_syntax::branches(node, ancestors);

    auto qualifier = callee;
    while (kind(qualifier) == "member_access_expression") {
      qualifier = child(qualifier, "expression");
    }
    call.supported = among(qualifier, {"identifier", "generic_name", "qualified_name",
                                       "alias_qualified_name", "this"});
    if (!constructor && kind(qualifier) == "identifier" &&
        values.count(std::string(name(qualifier))) != 0) {
      call.supported = false;
    }

    const auto list = child(node, "arguments");
    int position = 0;
    for (uint32_t index = 0; index < named_count(list); ++index) {
      const auto arg = ts_node_named_child(list, index);
      if (kind(arg) != "argument") {
        continue;
      }
      const auto keyword = child(arg, "name");
      const auto value = expression_child(arg, keyword);
      if (const auto comparison = string_comparison(value); !comparison.empty()) {
        if (!call.string_comparison.empty()) {
          call.string_comparison += ", ";
        }
        call.string_comparison += comparison;
      }
      const bool is_out = has_token(arg, "out");
      auto &argument = call.arguments.emplace_back(
          Argument{std::string(text(arg)), ++position, line(arg), column(arg), start(arg),
                   is_out ? Names{} : identifiers(value)});
      if (is_out && kind(value) == "identifier") {
        function.assignments.push_back(
            {std::string(name(value)), {}, end(node), 0, line(value), column(value),
             std::nullopt, call.branches});
      }
      if (present(keyword)) {
        const auto key = name(keyword);
        argument.kind = BindingKind::keyword;
        argument.keyword_length = static_cast<ByteOffset>(key.size());
        argument.keyword_offset = end(keyword) - start(arg) - argument.keyword_length;
      }
    }
    function.calls.push_back(std::move(call));
  }

  void local_bindings(const Function &function, TSNode body, Values &values) const {
    for (const auto &parameter : function.parameters) {
      values.insert(parameter.name);
    }
    syntax::walk(body, [&](TSNode node, const Nodes &) {
      if (among(node, {"variable_declarator", "local_function_statement",
                       "declaration_expression", "declaration_pattern"})) {
        const auto n = name(child(node, "name"));
        if (!n.empty()) {
          values.emplace(n);
        }
      }
      return !declaration(node) && !among(node, {"lambda_expression", "anonymous_method_expression"});
    });
  }

  void assign(Function &function, TSNode node, const Nodes &ancestors) const {
    const bool local = kind(node) == "variable_declarator";
    const auto target = child(node, local ? "name" : "left");
    if (kind(target) != "identifier") {
      return;
    }
    const auto value = local ? expression_child(node, target) : child(node, "right");
    if (!local && !present(value)) {
      return;
    }
    ByteOffset scope_end = 0;
    if (local) {
      const auto scope = std::find_if(ancestors.rbegin(), ancestors.rend(), [](TSNode parent) {
        return among(parent, {"block", "for_statement", "using_statement", "fixed_statement"});
      });
      if (scope != ancestors.rend()) {
        scope_end = end(*scope);
      }
    }
    auto references = identifiers(value);
    if (!local && text(child(node, "operator")) != "=") {
      references.emplace_back(name(target));
    }
    function.assignments.push_back(
        {std::string(name(target)), std::move(references), end(node), scope_end, line(target),
         column(target), result_call(value), lifecycle_syntax::branches(node, ancestors)});
  }

  void add_return(Function &function, TSNode root, const Nodes &ancestors) const {
    lifecycle_syntax::returned_expressions(expression_child(root), [&](TSNode value) {
      const auto expression = present(value) ? value : root;
      function.returns.push_back({line(root), column(root), start(expression), identifiers(value),
                                  result_call(value),
                                  lifecycle_syntax::branches_below(root, expression, ancestors),
                                  end(expression)});
    });
  }

  [[nodiscard]] bool parameter_read(TSNode node, const Nodes &ancestors, bool target) const {
    const auto parent = syntax::parent(ancestors);
    if ((target && kind(parent) != "assignment_expression") ||
        (kind(parent) == "assignment_expression" && ts_node_eq(node, child(parent, "left")) &&
         text(child(parent, "operator")) == "=") ||
        (kind(parent) == "argument" && has_token(parent, "out"))) {
      return false;
    }
    return !ts_node_eq(node, child(parent, "name")) && !ts_node_eq(node, child(parent, "type")) &&
           !among(parent, {"alias_qualified_name", "qualified_name", "generic_name",
                           "name_colon", "name_equals", "goto_statement"});
  }

  void collect(Function &function, TSNode body, Values values) const {
    local_bindings(function, body, values);
    syntax::walk(body, [&](TSNode node, const Nodes &ancestors) {
      if (declaration(node) || among(node, {"lambda_expression", "anonymous_method_expression"})) {
        return false;
      }
      if (callable_value(node)) {
        collect_call(function, node, ancestors, values);
      } else if (among(node, {"variable_declarator", "assignment_expression"})) {
        assign(function, node, ancestors);
      } else if (among(node, {"return_statement", "arrow_expression_clause"})) {
        add_return(function, node, ancestors);
      }
      return true;
    });
    if (!function.parameters.empty()) {
      ParameterReferences references(function, source_);
      syntax::walk(body, [&](TSNode node, const Nodes &ancestors) {
        if (kind(node) == "identifier") {
          references.add(node, [&](std::string_view /*name*/, bool target) {
            return parameter_read(node, ancestors, target);
          }, name(node));
        }
        return !declaration(node) &&
               !among(node, {"lambda_expression", "anonymous_method_expression", "type_argument_list"});
      });
      references.resolve(function, {});
    }
  }

  std::string_view source_;
};

enum class Receiver : std::uint8_t { implicit, instance, qualified, constructor };

CallResolution select(const std::vector<const Function *> &matches, Receiver receiver,
                            bool in_static_method) {
  const Function *selected = nullptr;
  bool unsupported = false;
  for (const auto *candidate : matches) {
    const bool static_only =
        receiver == Receiver::qualified || (receiver == Receiver::implicit && in_static_method);
    const bool instance_only = receiver == Receiver::instance || receiver == Receiver::constructor;
    if ((static_only && !candidate->static_member) || (instance_only && candidate->static_member)) {
      unsupported = true;
      continue;
    }
    if (selected != nullptr) {
      return {nullptr, "ambiguous"};
    }
    selected = candidate;
  }
  if (selected == nullptr) {
    return {nullptr, unsupported ? "unsupported" : "unresolved"};
  }
  return selected->eligible ? CallResolution{selected, "resolved"}
                            : CallResolution{nullptr, "unsupported"};
}
} // namespace

void extract_csharp(SourceFile &file, TSNode root, std::string_view source) {
  Extractor(source).extract(file, root);
}

CSharpResolver::CSharpResolver(const std::vector<SourceFile> &files,
                               const std::function<bool()> &cancelled) {
  for (const auto &file : files) {
    detail::check_cancelled(cancelled);
    if (file.language != "csharp") {
      continue;
    }
    for (const auto &function : file.functions) {
      detail::check_cancelled(cancelled);
      if (!function.scope.empty() && !function.file_local) {
        methods_[{function.scope, function.name}].push_back(&function);
      }
    }
  }
}

CallResolution CSharpResolver::resolve(const Function &caller, const Call &call) const {
  if (!call.supported) {
    return {nullptr, "unsupported"};
  }
  auto callee = trim(call.callee);
  const bool ctor = callee.size() > 3 && callee.substr(0, 3) == "new" &&
                   std::isspace(static_cast<unsigned char>(callee[3])) != 0;
  if (ctor) {
    callee = trim(callee.substr(3));
  }
  constexpr std::string_view global = "global::";
  const bool absolute = callee.substr(0, global.size()) == global;
  if (absolute) {
    callee.remove_prefix(global.size());
  }
  auto names = parts(callee);
  if (names.empty() || names.front() == "base") {
    return {nullptr, "unsupported"};
  }
  const auto member = names.back();
  if (!ctor) {
    names.pop_back();
  }
  const bool instance = !ctor && names == Names{"this"};
  auto receiver = Receiver::implicit;
  if (ctor) {
    receiver = Receiver::constructor;
  } else if (instance) {
    receiver = Receiver::instance;
  } else if (!names.empty()) {
    receiver = Receiver::qualified;
  }
  if (instance) {
    names.clear();
  }
  auto scope = absolute ? std::string{} : caller.scope;
  for (;;) {
    auto target = scope;
    join(target, names);
    const auto matches = methods_.find({target, member});
    if (matches != methods_.end()) {
      return select(matches->second, receiver, caller.static_member);
    }
    const auto parent = scope.rfind("::");
    if (scope.empty() || names.empty()) {
      return {};
    }
    scope.resize(parent == std::string::npos ? 0 : parent);
  }
}
} // namespace sq
