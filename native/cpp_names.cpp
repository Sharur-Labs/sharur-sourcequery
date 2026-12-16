#include "cpp_names.hpp"

#include "extract.hpp"

namespace sq {
namespace {
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

std::string_view spelling(TSNode node, std::string_view source) {
  const auto start = ts_node_start_byte(node);
  return source.substr(start, ts_node_end_byte(node) - start);
}

TSNode first_expression(TSNode node) {
  for (std::uint32_t index = 0; index < ts_node_named_child_count(node); ++index) {
    const auto candidate = ts_node_named_child(node, index);
    if (kind(candidate) != "comment") {
      return candidate;
    }
  }
  return {};
}

std::string qualified_name(TSNode node, std::string_view source, bool require_template) {
  std::string result;
  while (kind(node) == "qualified_identifier") {
    const auto scope = child(node, "scope");
    if (ts_node_is_null(scope)) {
      if (!result.empty()) {
        return {};
      }
    } else if (kind(scope) == "namespace_identifier" || kind(scope) == "identifier") {
      result += spelling(scope, source);
    } else {
      return {};
    }
    result += "::";
    node = child(node, "name");
  }
  if (require_template) {
    if (kind(node) != "template_function") {
      return {};
    }
    node = child(node, "name");
  }
  if (kind(node) != "identifier" || ts_node_is_missing(node)) {
    return {};
  }
  const auto name = spelling(node, source);
  if (require_template && (name == "const_cast" || name == "dynamic_cast" ||
                           name == "reinterpret_cast" || name == "static_cast")) {
    return {};
  }
  result += name;
  return result;
}

std::string namespace_name(TSNode node, std::string_view source) {
  if (kind(node) == "namespace_identifier") {
    return std::string(spelling(node, source));
  }
  std::string result;
  if (kind(node) == "nested_namespace_specifier") {
    for (std::uint32_t index = 0; index < ts_node_named_child_count(node); ++index) {
      const auto part = namespace_name(ts_node_named_child(node, index), source);
      if (!part.empty()) {
        if (!result.empty()) {
          result += "::";
        }
        result += part;
      }
    }
  }
  return result;
}

std::string using_target(TSNode node, std::string_view source) {
  for (std::uint32_t index = 0; index < ts_node_child_count(node); ++index) {
    const auto part = ts_node_child(node, index);
    if (kind(part) == "namespace" || kind(part) == "enum") {
      return {};
    }
    if (kind(part) == "qualified_identifier") {
      return qualified_name(part, source, false);
    }
  }
  return {};
}
} // namespace

std::string cpp_template_call_name(TSNode callee, std::string_view source) {
  if (ts_node_has_error(callee)) {
    return {};
  }
  while (kind(callee) == "parenthesized_expression") {
    callee = first_expression(callee);
  }
  return qualified_name(callee, source, true);
}

std::string CppUsingName::qualified() const {
  if (target.empty() || target.substr(0, 2) == "::") {
    return std::string(target);
  }
  std::string result = "::";
  if (!scope.empty()) {
    result += scope;
    result += "::";
  }
  result += target;
  return result;
}

CppUsingDeclarations::CppUsingDeclarations(TSNode root, std::string_view source) {
  namespaces_.push_back({ts_node_start_byte(root), ts_node_end_byte(root), {}});
  std::unordered_map<ByteOffset, std::size_t> owners;
  syntax::walk(root, [&](TSNode node, const auto &ancestors) {
    const auto parent = syntax::parent(ancestors);
    if (kind(node) != "namespace_definition" && kind(node) != "using_declaration") {
      return kind(node) == "translation_unit" || kind(node) == "declaration_list";
    }
    std::size_t owner = 0;
    if (kind(parent) != "translation_unit") {
      const auto found = owners.find(ts_node_start_byte(parent));
      if (found == owners.end() || kind(parent) != "declaration_list") {
        return false;
      }
      owner = found->second;
    }
    if (kind(node) == "namespace_definition") {
      auto name = namespaces_[owner].name;
      const auto suffix = namespace_name(child(node, "name"), source);
      if (!suffix.empty()) {
        if (!name.empty()) {
          name += "::";
        }
        name += suffix;
      }
      const auto body = child(node, "body");
      if (!ts_node_is_null(body)) {
        const auto start = ts_node_start_byte(body);
        owners.emplace(start, namespaces_.size());
        namespaces_.push_back({start, ts_node_end_byte(body), std::move(name)});
      }
      return true;
    }
    if (!ts_node_has_error(node)) {
      auto target = using_target(node, source);
      if (!target.empty()) {
        auto local = target.substr(target.rfind("::") + 2);
        names_[std::move(local)].push_back({owner, ts_node_end_byte(node), std::move(target)});
      }
    }
    return false;
  });
}

CppUsingName CppUsingDeclarations::lookup(std::string_view name, ByteOffset offset) const {
  if (names_.empty()) {
    return {};
  }
  const auto found = names_.find(std::string(name));
  if (found == names_.end()) {
    return {};
  }
  // Namespace ranges are nested and stored in preorder. The last containing
  // range supplies the syntactic namespace of the call or declaration.
  auto current = namespaces_.rbegin();
  while (current != namespaces_.rend() && (offset < current->start || offset >= current->end)) {
    ++current;
  }
  if (current == namespaces_.rend()) {
    return {};
  }
  CppUsingName result;
  for (const auto &declaration : found->second) {
    const auto &owner = namespaces_[declaration.owner];
    if (offset < declaration.visible_from || offset >= owner.end || offset < owner.start ||
        (owner.name != current->name && declaration.target.compare(0, 2, "::") != 0)) {
      continue;
    }
    if (result && (result.target != declaration.target || result.scope != owner.name)) {
      return {{}, {}, true};
    }
    result = {owner.name, declaration.target};
  }
  return result;
}
} // namespace sq
