#include "cpp_resolver.hpp"
#include "cancellation.hpp"

#include <algorithm>
#include <cctype>

namespace sq {
namespace {
constexpr CallResolution unsupported{nullptr, "unsupported"};
constexpr CallResolution ambiguous{nullptr, "ambiguous"};

std::string_view trim(std::string_view text) {
  const auto start = text.find_first_not_of(" \t\n\r\f\v");
  if (start == std::string_view::npos) {
    return {};
  }
  return text.substr(start, text.find_last_not_of(" \t\n\r\f\v") - start + 1);
}

bool identifier(std::string_view text) {
  return !text.empty() && std::isdigit(static_cast<unsigned char>(text.front())) == 0 &&
         std::all_of(text.begin(), text.end(), [](unsigned char character) {
           return std::isalnum(character) != 0 || character == '_' || character == '$' ||
                  character >= 0x80;
         });
}

std::string qualified_name(std::string_view text) {
  std::string name;
  text = trim(text);
  if (text.substr(0, 2) == "::") {
    name = "::";
    text.remove_prefix(2);
  }
  for (;;) {
    const auto separator = text.find("::");
    const auto part = trim(text.substr(0, separator));
    if (!identifier(part)) {
      return {};
    }
    name += part;
    if (separator == std::string_view::npos) {
      return name;
    }
    name += "::";
    text.remove_prefix(separator + 2);
  }
}

std::string_view parent_scope(std::string_view scope) {
  const auto separator = scope.rfind("::");
  return separator == std::string_view::npos ? std::string_view{} : scope.substr(0, separator);
}

std::string join(std::string_view scope, std::string_view name) {
  return scope.empty() ? std::string(name) : std::string(scope) + "::" + std::string(name);
}

void add_scope(std::set<std::string_view> &scopes, std::string_view scope) {
  while (!scope.empty() && scopes.insert(scope).second) {
    scope = parent_scope(scope);
  }
}

template <class Map, class Key>
const typename Map::mapped_type *lookup(const Map &map, const Key &key) {
  const auto found = map.find(key);
  return found == map.end() ? nullptr : &found->second;
}
} // namespace

CppResolver::CppResolver(const std::vector<SourceFile> &files,
                         const std::function<bool()> &cancelled) {
  for (const auto &file : files) {
    detail::check_cancelled(cancelled);
    if (file.language != "cpp") {
      continue;
    }
    auto &local = local_[&file];
    Scopes file_classes;
    for (const auto &owner : file.cpp_classes) {
      detail::check_cancelled(cancelled);
      shared_.owners.try_emplace(owner);
      file_classes.insert(owner);
      add_scope(shared_.scopes, owner);
    }
    for (const auto &owner : file.cpp_local_classes) {
      detail::check_cancelled(cancelled);
      local.owners.try_emplace(owner);
      add_scope(local.scopes, owner);
    }
    const auto add_method = [&](std::string_view entry) -> Method * {
      detail::check_cancelled(cancelled);
      const auto separator = entry.rfind("::");
      if (separator == std::string_view::npos) {
        return nullptr;
      }
      const auto owner = entry.substr(0, separator);
      const auto name = entry.substr(separator + 2);
      const bool file_local = local.owners.count(owner) != 0 ||
                              (name.empty() && file_classes.count(owner) == 0);
      auto &symbols = file_local ? local : shared_;
      auto &info = symbols.owners[owner];
      add_scope(symbols.scopes, owner);
      if (name.empty()) {
        info.blocked = true;
        return nullptr;
      }
      return &info.methods[name];
    };
    for (const auto &declared : file.cpp_declared_members) {
      add_method(declared);
    }
    for (const auto &blocked : file.cpp_blocked_members) {
      if (auto *method = add_method(blocked)) {
        method->blocked = true;
      }
    }
    for (const auto &static_member : file.cpp_static_members) {
      if (auto *method = add_method(static_member)) {
        method->static_member = true;
      }
    }
    for (const auto &function : file.functions) {
      detail::check_cancelled(cancelled);
      auto &symbols = function.file_local ? local : shared_;
      add_scope(symbols.scopes, function.scope);
      if (function.member && !function.scope.empty()) {
        symbols.owners.try_emplace(function.scope);
      }
    }
  }
  for (const auto &file : files) {
    detail::check_cancelled(cancelled);
    if (file.language != "cpp") {
      continue;
    }
    auto &local = local_.at(&file);
    for (const auto &function : file.functions) {
      detail::check_cancelled(cancelled);
      if (!is_member(file, function)) {
        continue;
      }
      auto &owners = function.file_local || local.owners.count(function.scope) != 0
                         ? local.owners
                         : shared_.owners;
      auto &method = owners[function.scope].methods[function.name];
      method.ambiguous = method.definition != nullptr;
      method.definition = &function;
      method.static_member = method.static_member || function.static_member;
    }
  }

  // Only after all headers have contributed their declarations can we tell
  // whether a method overrides a virtual base without spelling "override".
  struct Bases {
    std::vector<Owner *> direct;
    bool final_class = false;
  };
  std::map<Owner *, Bases> bases;
  for (const auto &file : files) {
    detail::check_cancelled(cancelled);
    if (file.language != "cpp") {
      continue;
    }
    auto &local = local_.at(&file).owners;
    for (const auto &edge : file.cpp_bases) {
      detail::check_cancelled(cancelled);
      auto &owners = local.count(edge.owner) ? local : shared_.owners;
      const auto derived = owners.find(edge.owner);
      if (derived == owners.end()) {
        continue;
      }
      const auto name = qualify(file, parent_scope(edge.owner), edge.base);
      auto &parents = bases[&derived->second];
      parents.final_class = edge.final_class;
      for (auto *scope : {&local, &shared_.owners}) {
        const auto base = scope->find(name);
        if (base != scope->end()) {
          parents.direct.push_back(&base->second);
        }
      }
    }
  }
  for (const auto &[derived, parents] : bases) {
    auto pending = parents.direct;
    std::set<Owner *> visited{derived};
    while (!pending.empty()) {
      detail::check_cancelled(cancelled);
      auto *base = pending.back();
      pending.pop_back();
      if (!visited.insert(base).second) {
        continue;
      }
      for (const auto &[name, inherited] : base->methods) {
        // An inherited declaration hides an unrelated free function.
        // Do not guess which base implementation would be selected.
        auto &member = derived->methods[name];
        if (!parents.final_class && (inherited.blocked || inherited.ambiguous)) {
          member.blocked = true;
        }
      }
      if (const auto *more = lookup(bases, base)) {
        pending.insert(pending.end(), more->direct.begin(), more->direct.end());
      }
    }
  }
}

const CppResolver::Owner *CppResolver::local_owner(const SourceFile &source,
                                                  std::string_view name) const {
  const auto *symbols = lookup(local_, &source);
  return symbols == nullptr ? nullptr : lookup(symbols->owners, name);
}

const CppResolver::Owner *CppResolver::shared_owner(std::string_view name) const {
  return lookup(shared_.owners, name);
}

bool CppResolver::is_member(const SourceFile &source, const Function &function) const {
  return source.language == "cpp" && !function.scope.empty() &&
         (function.member || local_owner(source, function.scope) != nullptr ||
          shared_owner(function.scope) != nullptr);
}

std::string CppResolver::qualify(const SourceFile &source, std::string_view scope,
                                 std::string_view name) const {
  if (name.substr(0, 2) == "::") {
    return std::string(name.substr(2));
  }
  const auto head = name.substr(0, name.find("::"));
  const auto *local = lookup(local_, &source);
  while (!scope.empty()) {
    const auto prefix = join(scope, head);
    if (shared_.scopes.count(prefix) != 0 ||
        (local != nullptr && local->scopes.count(prefix) != 0)) {
      // Lookup of the rest of a qualified name stays inside the first scope found.
      break;
    }
    scope = parent_scope(scope);
  }
  return join(scope, name);
}

std::optional<CallResolution> CppResolver::select(const SourceFile &source,
                                                 std::string_view owner,
                                                 std::string_view member,
                                                 bool implicit, bool static_only) const {
  const auto *local = local_owner(source, owner);
  const auto *shared = shared_owner(owner);
  if (local != nullptr && shared != nullptr) {
    return ambiguous;
  }
  const auto *info = local == nullptr ? shared : local;
  if (info == nullptr) {
    return std::nullopt;
  }
  for (auto scope = parent_scope(owner); !scope.empty(); scope = parent_scope(scope)) {
    const auto *prefix = local_owner(source, scope);
    if (prefix != nullptr && prefix->blocked) {
      return unsupported;
    }
  }
  const auto *method = lookup(info->methods, member);
  if (method != nullptr && method->ambiguous) {
    return ambiguous;
  }
  if (info->blocked || (method != nullptr && method->blocked)) {
    return unsupported;
  }
  if (method == nullptr) {
    return implicit ? std::nullopt : std::optional<CallResolution>{CallResolution{}};
  }
  const auto *target = method->definition;
  if (target == nullptr) {
    return CallResolution{};
  }
  if ((!target->member && !target->eligible) || (static_only && !method->static_member)) {
    return unsupported;
  }
  return CallResolution{target, "resolved"};
}

std::optional<CallResolution> CppResolver::resolve(const SourceFile &source,
                                                  const Function &caller,
                                                  const Call &call) const {
  if (call.receiver == 0 && !call.supported) {
    return unsupported;
  }
  const std::string_view canonical =
      call.cpp_name != 0 && call.cpp_name <= source.cpp_call_names.size()
          ? source.cpp_call_names[call.cpp_name - 1]
          : std::string_view{};
  const bool in_member = (caller.member || caller.eligible) && is_member(source, caller);
  bool static_caller = caller.static_member;
  if (in_member && !static_caller) {
    const auto *owner = local_owner(source, caller.scope);
    if (owner == nullptr) {
      owner = shared_owner(caller.scope);
    }
    const auto *method = owner == nullptr ? nullptr : lookup(owner->methods, caller.name);
    static_caller = method != nullptr && !method->ambiguous && !method->blocked &&
                    method->static_member;
  }
  if (call.receiver != 0) {
    if (call.receiver > source.receiver_types.size()) {
      return unsupported;
    }
    auto member = canonical;
    if (member.empty()) {
      const std::string_view callee = call.callee;
      const auto separator = callee.find_first_of(".-");
      if (separator == std::string_view::npos || !identifier(trim(callee.substr(0, separator)))) {
        return unsupported;
      }
      const auto field = callee.substr(separator);
      member = trim(field.substr(field.substr(0, 2) == "->" ? 2 : 1));
    }
    if (!identifier(member)) {
      return unsupported;
    }
    const auto &receiver = source.receiver_types[call.receiver - 1];
    if (receiver == "this") {
      if (!in_member || static_caller) {
        return unsupported;
      }
      return select(source, caller.scope, member, false, false).value_or(CallResolution{});
    }
    const auto type = qualified_name(receiver);
    if (type.empty()) {
      return unsupported;
    }
    return select(source, qualify(source, caller.scope, type), member, false, false)
        .value_or(CallResolution{});
  }
  const auto name = qualified_name(call.callee.find('<') != std::string::npos && !canonical.empty()
                                       ? canonical
                                       : std::string_view(call.callee));
  if (name.empty()) {
    return std::nullopt;
  }
  const auto separator = name.rfind("::");
  if (separator == std::string::npos) {
    if (in_member) {
      for (std::string_view scope = caller.scope; !scope.empty(); scope = parent_scope(scope)) {
        if (auto method = select(source, scope, name, true, static_caller || scope != caller.scope)) {
          return method;
        }
      }
    }
    return std::nullopt;
  }
  if (separator == 0) {
    return std::nullopt;
  }
  const std::string_view parts = name;
  const auto owner = qualify(source, caller.scope, parts.substr(0, separator));
  return select(source, owner, parts.substr(separator + 2), false,
                !in_member || static_caller || owner != caller.scope);
}
} // namespace sq
