#include "extract.hpp"
#include "uses.hpp"

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

bool present(TSNode node) { return !ts_node_is_null(node) && !ts_node_is_missing(node); }
uint32_t named_count(TSNode node) { return present(node) ? ts_node_named_child_count(node) : 0; }
bool in_block(const std::vector<TSNode> &ancestors) {
  return std::any_of(ancestors.begin(), ancestors.end(), [](TSNode ancestor) {
    return among(ancestor, {"block", "do_block", "lambda"});
  });
}

int line(TSNode node) { return static_cast<int>(ts_node_start_point(node).row) + 1; }
int column(TSNode node) { return static_cast<int>(ts_node_start_point(node).column) + 1; }

std::string text(std::string_view source, TSNode node) {
  if (!present(node)) {
    return {};
  }
  const auto start = ts_node_start_byte(node);
  return std::string(source.substr(start, ts_node_end_byte(node) - start));
}

bool method(TSNode node) { return among(node, {"method", "singleton_method"}); }

std::string constant_path(std::string_view source, TSNode node) {
  if (kind(node) == "constant") {
    return text(source, node);
  }
  if (kind(node) != "scope_resolution") {
    return {};
  }
  const auto scope = child(node, "scope");
  const auto name = child(node, "name");
  auto prefix = constant_path(source, scope);
  if (!present(name) || (present(scope) && prefix.empty())) {
    return {};
  }
  return prefix + "::" + text(source, name);
}

void method_scope(Function &function, TSNode node, const std::vector<TSNode> &ancestors,
                  std::string_view source) {
  std::string owner;
  bool singleton = false;
  for (const auto ancestor : ancestors) {
    if (among(ancestor, {"class", "module"})) {
      const auto name = constant_path(source, child(ancestor, "name"));
      if (name.empty()) {
        function.eligible = false;
        return;
      }
      if (name.compare(0, 2, "::") == 0) {
        owner = name.substr(2);
      } else {
        if (!owner.empty()) {
          owner += "::";
        }
        owner += name;
      }
      singleton = false;
    } else if (kind(ancestor) == "singleton_class") {
      if (singleton || owner.empty() || kind(child(ancestor, "value")) != "self") {
        function.eligible = false;
        return;
      }
      singleton = true;
    } else if (method(ancestor) || among(ancestor, {"block", "do_block", "lambda"})) {
      function.eligible = false;
      return;
    }
  }
  if (kind(node) == "singleton_method") {
    if (singleton) {
      function.eligible = false;
      return;
    }
    const auto object = child(node, "object");
    if (kind(object) != "self") {
      const auto name = constant_path(source, object);
      if (name.compare(0, 2, "::") == 0) {
        owner = name.substr(2);
      } else if (owner.empty()) {
        owner = name;
      } else {
        function.eligible = false;
        return;
      }
    }
    singleton = true;
  }
  if (singleton && owner.empty()) {
    function.eligible = false;
  }
  if (!owner.empty()) {
    function.scope = owner + (singleton ? "." : "#");
  }
}

TSNode parameter_name(TSNode parameter) {
  if (kind(parameter) == "identifier") {
    return parameter;
  }
  return child(parameter, "name");
}

BindingKind parameter_kind(TSNode parameter) {
  if (kind(parameter) == "keyword_parameter") {
    return BindingKind::keyword_only;
  }
  if (kind(parameter) == "splat_parameter") {
    return BindingKind::variadic_positional;
  }
  if (kind(parameter) == "hash_splat_parameter") {
    return BindingKind::variadic_keyword;
  }
  if (among(parameter, {"identifier", "optional_parameter"})) {
    return BindingKind::positional_only;
  }
  return BindingKind::unsupported;
}

void extract_parameters(Function &function, TSNode parameters, std::string_view source) {
  std::size_t first_optional = 0;
  bool optional = false;
  bool rest = false;
  int position = 0;
  for (uint32_t index = 0; index < named_count(parameters); ++index) {
    const auto parameter = ts_node_named_child(parameters, index);
    const auto type = kind(parameter);
    if (type == "comment") {
      continue;
    }
    ++position;
    auto binding = parameter_kind(parameter);
    if (type == "optional_parameter" && !optional) {
      optional = true;
      first_optional = function.parameters.size();
    }
    if (type == "splat_parameter") {
      rest = true;
    }
    if (optional && among(parameter, {"identifier", "destructured_parameter"})) {
      // Ruby binds trailing required arguments from the end of the argument list.
      // Record the names but keep call links for this part of the signature unmapped.
      for (auto index = first_optional; index < function.parameters.size(); ++index) {
        if (function.parameters[index].kind == BindingKind::positional_only) {
          function.parameters[index].kind = BindingKind::unsupported;
        }
      }
      optional = false;
      rest = true;
    }
    if (rest && binding == BindingKind::positional_only) {
      binding = BindingKind::unsupported;
    }
    const auto name = parameter_name(parameter);
    if (present(name)) {
      function.parameters.push_back(
          {text(source, name), position, line(name), column(name), binding});
    }
  }
}

Names block_bindings(std::string_view source, const std::vector<TSNode> &ancestors) {
  Names result;
  for (const auto ancestor : ancestors) {
    if (!among(ancestor, {"block", "do_block", "lambda"})) {
      continue;
    }
    syntax::walk(child(ancestor, "parameters"), [&](TSNode node, const auto &) {
      if (kind(node) == "identifier") {
        result.push_back(text(source, node));
        return false;
      }
      const auto name = parameter_name(node);
      if (present(name)) {
        result.push_back(text(source, name));
        return false;
      }
      return true;
    });
  }
  return result;
}

Names identifiers(std::string_view source, TSNode expression, const Names &shadowed) {
  Names names;
  syntax::walk(expression, [&](TSNode node, const auto &) {
    if (method(node) || among(node, {"call", "block", "do_block", "lambda"})) {
      return false;
    }
    const bool shorthand = kind(node) == "pair" && !present(child(node, "value")) &&
                           kind(child(node, "key")) == "hash_key_symbol";
    if (kind(node) == "identifier" || shorthand) {
      const auto name = text(source, shorthand ? child(node, "key") : node);
      if (std::find(shadowed.begin(), shadowed.end(), name) == shadowed.end() &&
          std::find(names.begin(), names.end(), name) == names.end()) {
        names.push_back(name);
      }
      return false;
    }
    return true;
  });
  return names;
}

BranchPath branches(TSNode node, const std::vector<TSNode> &ancestors) {
  BranchPath path;
  for (std::size_t index = 1; index <= ancestors.size(); ++index) {
    const auto control = ancestors[index - 1];
    const auto body = index < ancestors.size() ? ancestors[index] : node;
    if (among(control, {"if", "unless", "elsif", "conditional"})) {
      const auto alternative = child(control, "alternative");
      const auto exhaustive = kind(alternative) == "else" || kind(control) == "conditional" ? 2 : 0;
      if (ts_node_eq(body, child(control, "consequence"))) {
        path.push_back(lifecycle_syntax::arm(control, body, kind(control), exhaustive));
      } else if (ts_node_eq(body, alternative)) {
        path.push_back(lifecycle_syntax::arm(control, body, "else", exhaustive));
      }
    } else if (among(control, {"if_modifier", "unless_modifier", "while", "until", "for",
                               "while_modifier", "until_modifier"}) &&
               ts_node_eq(body, child(control, "body"))) {
      path.push_back(lifecycle_syntax::arm(control, body, kind(control)));
    }
  }
  return path;
}

BindingKind argument_kind(TSNode node) {
  if (kind(node) == "pair") {
    return kind(child(node, "key")) == "hash_key_symbol" ? BindingKind::keyword
                                                         : BindingKind::variadic_keyword;
  }
  if (among(node, {"splat_argument", "forward_argument"})) {
    return BindingKind::variadic_positional;
  }
  if (kind(node) == "hash_splat_argument") {
    return BindingKind::variadic_keyword;
  }
  if (kind(node) == "block_argument") {
    return BindingKind::unsupported;
  }
  return BindingKind::positional;
}

void extract_call(Function &function, TSNode node, std::string_view source,
                  const std::vector<TSNode> &ancestors) {
  const auto receiver = child(node, "receiver");
  const auto name = kind(node) == "super" ? node : child(node, "method");
  const auto last = present(name) ? name : child(node, "operator");
  if (!present(last)) {
    return;
  }
  const auto start = ts_node_start_byte(present(receiver) ? receiver : last);
  const auto end = ts_node_end_byte(last);
  Call call{std::string(source.substr(start, end - start)), line(node), column(node), {}};
  call.offset = ts_node_start_byte(node);
  call.end_offset = ts_node_end_byte(node);
  call.branches = branches(node, ancestors);
  const auto constant_receiver = !constant_path(source, receiver).empty();
  const auto lexical_receiver = !present(receiver) || kind(receiver) == "self";
  call.supported =
      among(name, {"identifier", "operator", "constant"}) &&
      (constant_receiver || (lexical_receiver && function.eligible && !in_block(ancestors))) &&
      !ts_node_has_error(node);
  const auto shadowed = block_bindings(source, ancestors);
  const auto arguments = child(node, "arguments");
  for (uint32_t index = 0; index < named_count(arguments); ++index) {
    const auto argument = ts_node_named_child(arguments, index);
    if (!present(argument) || kind(argument) == "comment") {
      continue;
    }
    Argument record{text(source, argument),
                    static_cast<int>(call.arguments.size()) + 1,
                    line(argument),
                    column(argument),
                    ts_node_start_byte(argument),
                    identifiers(source, argument, shadowed),
                    argument_kind(argument)};
    if (record.kind == BindingKind::keyword) {
      const auto key = child(argument, "key");
      record.keyword_offset = ts_node_start_byte(key) - record.offset;
      record.keyword_length = ts_node_end_byte(key) - ts_node_start_byte(key);
    }
    // Keep the written key even for pairs whose binding is ambiguous, such
    // as hash rockets. Expansion syntax matters separately from binding.
    if (kind(argument) == "pair") {
      record.keyword_key = text(source, child(argument, "key"));
    } else if (kind(argument) == "splat_argument") {
      record.splat = "*";
    } else if (kind(argument) == "hash_splat_argument") {
      record.splat = "**";
    } else if (kind(argument) == "forward_argument") {
      record.splat = "...";
    }
    call.arguments.push_back(std::move(record));
  }
  // Tag the written dispatch site without resolving a computed target or
  // changing the callee used by ordinary navigation.
  const auto method_name = text(source, name);
  if (method_name == "send" || method_name == "public_send" || method_name == "method_missing") {
    call.dispatch_kind = "dynamic";
    if (!call.arguments.empty()) {
      call.dispatch_target = call.arguments.front().text;
    }
  } else if (method_name == "constantize" || method_name == "permit!") {
    call.dispatch_kind = method_name == "constantize" ? "dynamic" : "mass_assignment";
    call.dispatch_target = text(source, receiver);
  }
  function.calls.push_back(std::move(call));
}

std::optional<CallSite> result_call(TSNode node) {
  if (kind(node) != "call" || ts_node_has_error(node)) {
    return std::nullopt;
  }
  return CallSite{ts_node_start_byte(node), ts_node_end_byte(node)};
}

void extract_assignment(Function &function, TSNode node, std::string_view source,
                        const std::vector<TSNode> &ancestors) {
  const auto name = child(node, "left");
  if (in_block(ancestors)) {
    return;
  }
  if (among(name, {"left_assignment_list", "destructured_left_assignment"})) {
    syntax::walk(name, [&](TSNode target, const auto &) {
      if (kind(target) == "identifier") {
        function.assignments.push_back({text(source, target),
                                        {},
                                        ts_node_end_byte(node),
                                        0,
                                        line(target),
                                        column(target),
                                        std::nullopt,
                                        branches(node, ancestors)});
        return false;
      }
      return among(target,
                   {"left_assignment_list", "destructured_left_assignment", "rest_assignment"});
    });
    return;
  }
  if (kind(name) != "identifier") {
    return;
  }
  const auto value = child(node, "right");
  auto references = identifiers(source, value, {});
  if (kind(node) == "operator_assignment") {
    references.push_back(text(source, name));
  }
  function.assignments.push_back({text(source, name), std::move(references), ts_node_end_byte(node),
                                  0, line(name), column(name),
                                  kind(node) == "assignment" ? result_call(value) : std::nullopt,
                                  branches(node, ancestors)});
}

void extract_return(Function &function, TSNode node, TSNode value, std::string_view source,
                    const std::vector<TSNode> &ancestors) {
  const auto offset = present(value) ? ts_node_start_byte(value) : ts_node_end_byte(node);
  function.returns.push_back({line(node), column(node), offset,
                              identifiers(source, value, block_bindings(source, ancestors)),
                              result_call(value), branches(node, ancestors),
                              present(value) ? ts_node_end_byte(value) : offset});
}

TSNode last_statement(TSNode body) {
  for (auto count = named_count(body); count != 0; --count) {
    const auto last = ts_node_named_child(body, count - 1);
    if (!among(last, {"comment", "empty_statement"})) {
      return last;
    }
  }
  return {};
}

bool nested_definition(TSNode node) {
  return method(node) || among(node, {"class", "module", "singleton_class"});
}

void extract_parameter_uses(Function &function, TSNode body, std::string_view source) {
  ParameterReferences references(function, source);
  syntax::walk(body, [&](TSNode node, const std::vector<TSNode> &ancestors) {
    const auto parent = syntax::parent(ancestors);
    const bool shorthand = kind(node) == "hash_key_symbol" && kind(parent) == "pair" &&
                           !present(child(parent, "value"));
    if (kind(node) == "identifier" || shorthand) {
      references.add(node, [&](std::string_view name, bool target) {
        if ((target && kind(parent) != "operator_assignment") ||
            ts_node_eq(node, child(parent, "method")) ||
            (kind(parent) == "assignment" && ts_node_eq(node, child(parent, "left"))) ||
            among(parent, {"left_assignment_list", "destructured_left_assignment", "rest_assignment"})) {
          return false;
        }
        const auto shadowed = block_bindings(source, ancestors);
        return std::find(shadowed.begin(), shadowed.end(), name) == shadowed.end();
      });
    }
    return !nested_definition(node) &&
           !among(node, {"parameters", "block_parameters", "lambda_parameters"});
  });
  references.resolve(function, {});
}

void extract_body(Function &function, TSNode node, std::string_view source) {
  const auto body = child(node, "body");
  const auto tail = kind(body) == "body_statement" ? last_statement(body) : body;
  syntax::walk(body, [&](TSNode statement, const std::vector<TSNode> &ancestors) {
    if (nested_definition(statement)) {
      return false;
    }
    if (kind(statement) == "call" ||
        (kind(statement) == "super" && kind(syntax::parent(ancestors)) != "call")) {
      extract_call(function, statement, source, ancestors);
    } else if (among(statement, {"assignment", "operator_assignment"})) {
      extract_assignment(function, statement, source, ancestors);
    } else if (kind(statement) == "return" && !in_block(ancestors)) {
      const auto values = ts_node_named_child(statement, 0);
      const auto value = named_count(values) == 1 ? ts_node_named_child(values, 0) : values;
      extract_return(function, statement, value, source, ancestors);
    }
    if (ts_node_eq(tail, statement) &&
        among(statement, {"call", "identifier", "string", "integer", "float", "array", "hash",
                          "true", "false", "nil", "binary", "unary", "element_reference"})) {
      extract_return(function, statement, statement, source, ancestors);
    }
    return true;
  });
  if (!function.parameters.empty()) {
    extract_parameter_uses(function, body, source);
  }
}
} // namespace

void extract_ruby(SourceFile &file, TSNode root, std::string_view source) {
  // Top-level dispatch has no method owner. Keep these sites separate from
  // ordinary class macros and from any calls within a method body.
  Function module{};
  module.name = "<module>";
  module.eligible = false;
  module.line = module.column = 1;
  module.end_line = static_cast<int>(ts_node_end_point(root).row) + 1;
  syntax::walk(root, [&](TSNode node, const std::vector<TSNode> &ancestors) {
    if (kind(node) == "call" &&
        std::none_of(ancestors.begin(), ancestors.end(), method)) {
      const auto name = text(source, child(node, "method"));
      if (name == "send" || name == "public_send" || name == "method_missing" ||
          name == "constantize" || name == "permit!") {
        extract_call(module, node, source, ancestors);
      }
    }
    if (!method(node) || !present(child(node, "name"))) {
      return true;
    }
    Function function{text(source, child(node, "name")),
                      line(node),
                      column(node),
                      static_cast<int>(ts_node_end_point(node).row) + 1,
                      {},
                      {},
                      {},
                      !ts_node_has_error(node),
                      false,
                      false,
                      {},
                      {}};
    method_scope(function, node, ancestors, source);
    extract_parameters(function, child(node, "parameters"), source);
    extract_body(function, node, source);
    file.functions.push_back(std::move(function));
    return true;
  });
  if (!module.calls.empty()) {
    file.functions.insert(file.functions.begin(), std::move(module));
  }
}
} // namespace sq
