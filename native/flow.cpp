#include "flow.hpp"
#include "cancellation.hpp"
#include "cpp_resolver.hpp"
#include "csharp.hpp"
#include "java.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace sq {
namespace {
// Positive keys denote formal positions. Negative keys identify call results
// within this function, so each result follows the same lexical alias rules.
using Origins = std::map<std::int64_t, std::size_t>;
using ResultSites = std::map<std::pair<ByteOffset, ByteOffset>, std::int64_t>;

struct Alias {
  const Assignment *assignment;
  std::size_t previous;
  std::size_t length;
};

struct Binding {
  std::size_t scope_end;
  Origins origins;
  int formal = 0;
};

class Bindings {
public:
  explicit Bindings(const std::vector<Parameter> &parameters) {
    for (const auto &parameter : parameters) {
      parameters_.emplace(parameter.position, &parameter);
      bindings_[parameter.name].push_back({0, {{parameter.position, 0}}, parameter.position});
    }
  }

  Origins origins(const Identifiers &names, std::size_t offset, const Assignment *target = nullptr) {
    Origins result;
    for (const auto &name : names) {
      const auto *binding = lookup(name, offset);
      if (binding == nullptr) {
        continue;
      }
      for (const auto &[position, alias] : binding->origins) {
        const std::string_view previous_name =
            alias == 0 ? parameters_.at(static_cast<int>(position))->name
                       : aliases_[alias].assignment->name;
        const bool renamed = target != nullptr && !target->name.empty() &&
                             target->name != previous_name;
        const auto length = aliases_[alias].length + static_cast<std::size_t>(renamed);
        const auto old = result.find(position);
        if (old != result.end() && aliases_[old->second].length <= length) {
          continue;
        }
        if (renamed) {
          aliases_.push_back({target, alias, length});
        }
        result[position] = renamed ? aliases_.size() - 1 : alias;
      }
    }
    return result;
  }

  void bind_result(const Assignment &assignment, std::int64_t site, Origins &origins) {
    aliases_.push_back({&assignment, 0, 1});
    origins.emplace(site, aliases_.size() - 1);
  }

  void assign(const Assignment &assignment, Origins origins) {
    auto &stack = bindings_[assignment.name];
    expire(stack, assignment.offset);
    if (!stack.empty() &&
        (assignment.scope_end == 0 || assignment.scope_end == stack.back().scope_end)) {
      stack.back().origins = std::move(origins);
    } else {
      stack.push_back({assignment.scope_end, std::move(origins)});
    }
  }

  void alias_assignments(std::size_t alias, std::vector<const Assignment *> &assignments) const {
    assignments.resize(aliases_[alias].length);
    for (auto item = assignments.rbegin(); item != assignments.rend(); ++item) {
      const auto &step = aliases_[alias];
      *item = step.assignment;
      alias = step.previous;
    }
  }

  Parameter const *parameter(int position) const { return parameters_.at(position); }

  void save_aliases(Function &function, std::uint32_t last) const {
    const auto base = function.parameter_use_aliases.size();
    function.parameter_use_aliases.reserve(base + last);
    for (std::size_t id = 1; id <= last; ++id) {
      const auto &alias = aliases_[id];
      const auto index = alias.assignment - function.assignments.data();
      const auto previous = alias.previous == 0 ? 0 : base + alias.previous;
      function.parameter_use_aliases.push_back(
          {static_cast<std::uint32_t>(index), static_cast<std::uint32_t>(previous)});
    }
  }

  const Binding *lookup(std::string_view name, std::size_t offset) {
    const auto binding = bindings_.find(name);
    if (binding == bindings_.end()) {
      return nullptr;
    }
    auto &stack = binding->second;
    expire(stack, offset);
    return stack.empty() ? nullptr : &stack.back();
  }

private:
  static void expire(std::vector<Binding> &stack, std::size_t offset) {
    while (!stack.empty() && stack.back().scope_end != 0 && stack.back().scope_end <= offset) {
      stack.pop_back();
    }
  }

  std::unordered_map<int, const Parameter *> parameters_;
  std::unordered_map<std::string_view, std::vector<Binding>> bindings_;
  std::vector<Alias> aliases_{{nullptr, 0, 0}};
};

class AssignmentWalk {
public:
  explicit AssignmentWalk(const Function &function,
                          const std::vector<Assignment> &shadow_declarations = {})
      : bindings(function.parameters) {
    assignments_.reserve(function.assignments.size() + shadow_declarations.size());
    for (const auto &shadow : shadow_declarations) {
      // Shadow declarations hide names but cannot supply a value. Alias steps
      // must always refer to the function's own assignments.
      if (!shadow.identifiers.empty()) {
        throw std::invalid_argument("Shadow declarations cannot have value references.");
      }
      assignments_.push_back(&shadow);
    }
    for (const auto &assignment : function.assignments) {
      assignments_.push_back(&assignment);
    }
    std::stable_sort(assignments_.begin(), assignments_.end(), [](const auto *left, const auto *right) {
      return left->offset < right->offset;
    });
  }

  void advance(std::size_t offset, const ResultSites *sites = nullptr) {
    while (next_ < assignments_.size() && assignments_[next_]->offset <= offset) {
      // Parallel assignment reads every right-hand side before writing any target.
      const auto assignment_offset = assignments_[next_]->offset;
      std::vector<std::pair<const Assignment *, Origins>> updates;
      while (next_ < assignments_.size() && assignments_[next_]->offset == assignment_offset) {
        const auto *assignment = assignments_[next_++];
        auto origins = bindings.origins(assignment->identifiers, assignment_offset, assignment);
        if (sites && assignment->result_call) {
          const auto span = *assignment->result_call;
          const auto site = sites->find({span.offset, span.end_offset});
          if (site != sites->end()) {
            bindings.bind_result(*assignment, site->second, origins);
          }
        }
        updates.emplace_back(assignment, std::move(origins));
      }
      for (auto &[assignment, origins] : updates) {
        bindings.assign(*assignment, std::move(origins));
      }
    }
  }

  Bindings bindings;

private:
  std::vector<const Assignment *> assignments_;
  std::size_t next_ = 0;
};

namespace fs = std::filesystem;

bool ecmascript(std::string_view language) {
  return language == "javascript" || language == "typescript" || language == "tsx";
}

bool c_family(std::string_view language) { return language == "c" || language == "cpp"; }

std::string_view trim(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
    text.remove_suffix(1);
  }
  return text;
}

bool identifier(std::string_view text) {
  if (text.empty() || std::isdigit(static_cast<unsigned char>(text.front())) != 0) {
    return false;
  }
  return std::all_of(text.begin(), text.end(), [](unsigned char character) {
    return std::isalnum(character) != 0 || character == '_' || character == '$' ||
           character >= 0x80;
  });
}

Names name_parts(std::string_view name, std::string_view separator) {
  Names result;
  name = trim(name);
  if (separator == "::" && name.substr(0, 2) == "::") {
    result.emplace_back();
    name.remove_prefix(2);
  }
  auto end = name.find(separator);
  while (true) {
    const auto part = trim(name.substr(0, end));
    if (!identifier(part)) {
      return {};
    }
    result.emplace_back(part);
    if (end == std::string_view::npos) {
      return result;
    }
    name.remove_prefix(end + separator.size());
    end = name.find(separator);
  }
}

std::string qualified(const Names &prefix, const Names &suffix) {
  std::string name;
  for (const auto *parts : {&prefix, &suffix}) {
    for (const auto &part : *parts) {
      if (!name.empty()) {
        name += "::";
      }
      name += part;
    }
  }
  return name;
}

Names path_parts(const fs::path &path) {
  Names names;
  for (const auto &part : path) {
    if (!part.empty() && part != ".") {
      names.push_back(part.generic_string());
    }
  }
  return names;
}

std::string directory(const fs::path &path) {
  const auto parent = path.parent_path();
  return parent.empty() ? "." : parent.generic_string();
}

std::string repository_path(const fs::path &path) {
  auto normalized = path.lexically_normal();
  if (normalized.filename().empty()) {
    normalized = normalized.parent_path();
  }
  return normalized.empty() ? "." : normalized.generic_string();
}

bool inside_repository(const fs::path &path) {
  return path.empty() || (!path.is_absolute() && *path.begin() != "..");
}

template <class T> struct Candidates {
  const T *value = nullptr;
  bool ambiguous = false;
};

template <class T> void add_candidate(Candidates<T> &matches, const T *candidate) {
  if (matches.value == nullptr) {
    matches.value = candidate;
  } else if (matches.value != candidate) {
    matches.ambiguous = true;
  }
}

template <class Map, class Key> typename Map::mapped_type find(const Map &index, const Key &key) {
  const auto entry = index.find(key);
  return entry == index.end() ? typename Map::mapped_type{} : entry->second;
}

constexpr CallResolution ambiguous{nullptr, "ambiguous"};
constexpr CallResolution unsupported{nullptr, "unsupported"};

CallResolution resolve_match(Candidates<Function> candidates) {
  if (candidates.ambiguous) {
    return ambiguous;
  }
  return candidates.value == nullptr ? CallResolution{} : CallResolution{candidates.value, "resolved"};
}

struct Location {
  std::string group;
  Names prefix;
};

using RustRoots = std::map<fs::path, std::vector<fs::path>>;

bool rust_crate_root(const fs::path &path) {
  return path.filename() == "main.rs" || path.filename() == "lib.rs";
}

Location rust_location(const fs::path &path, const RustRoots &roots) {
  if (rust_crate_root(path)) {
    return {repository_path(path), {}};
  }

  auto root = path.parent_path();
  std::string crate;
  for (auto ancestor = root;; ancestor = ancestor.parent_path()) {
    const auto candidates = roots.find(ancestor);
    if (candidates != roots.end()) {
      root = ancestor;
      // Module paths alone cannot identify ownership when roots share a directory.
      if (candidates->second.size() == 1) {
        crate = repository_path(candidates->second.front());
      }
      break;
    }
    if (ancestor.empty() || ancestor == ancestor.parent_path()) {
      break;
    }
  }
  auto parts = path_parts(path.lexically_relative(root).parent_path());
  if (path.filename() != "mod.rs") {
    parts.push_back(path.stem().generic_string());
  }
  return {std::move(crate), std::move(parts)};
}

class Resolver {
public:
  Resolver(const std::vector<SourceFile> &files, const std::function<bool()> &cancelled)
      : cpp_(files, cancelled), java_(files, cancelled), csharp_(files, cancelled) {
    RustRoots rust_roots;
    for (const auto &file : files) {
      detail::check_cancelled(cancelled);
      if (ecmascript(file.language)) {
        files_.emplace(repository_path(file.path), &file);
      } else if (file.language == "cpp") {
        for (const auto &name : file.cpp_return_blocked_factories) {
          detail::check_cancelled(cancelled);
          if (!name.empty() && name.back() != ':') {
            cpp_prototypes_.insert(name);
          }
        }
      } else if (file.language == "rust") {
        const fs::path path(repository_path(file.path));
        if (rust_crate_root(path)) {
          rust_roots[path.parent_path()].push_back(path);
        }
      }
    }
    for (const auto &file : files) {
      detail::check_cancelled(cancelled);
      index(file, rust_roots, cancelled);
    }
    // Imported bases need the complete package and import indexes.
    for (const auto &file : files) {
      detail::check_cancelled(cancelled);
      for (const auto &base : file.python_bases) {
        const auto parts = name_parts(base, ".");
        if (parts.empty()) {
          continue;
        }
        const auto candidate = find(imports_, Symbols{file.path, parts.front()});
        if (!candidate.value || candidate.ambiguous) {
          continue;
        }
        const auto &binding = *candidate.value;
        auto module = binding.module;
        if (parts.size() == 2 && !binding.member.empty()) {
          // from . import base; class Child(base.Parent)
          if (!module.empty() && module.back() != '.') {
            module += '.';
          }
          module += binding.member;
        } else if (parts.size() == 1 && binding.member.empty()) {
          continue;
        }
        const auto parent = python_module(file, module);
        if (parent.value && !parent.ambiguous) {
          subclassed_.emplace(parent.value->path, parts.size() == 1 ? binding.member : parts.back());
        }
      }
    }
  }

  [[nodiscard]] CallResolution resolve(const SourceFile &source, const Function &caller,
                                   const Call &call) const {
    // JSX attributes consume their expression without dispatching a function.
    // Rust boundary labels describe real calls, which keep normal resolution.
    if (call.boundary_sink && (source.language == "javascript" || source.language == "tsx")) {
      return {nullptr, "sink"};
    }
    if (source.language == "cpp" && call.cpp_receiver_initializer) {
      return resolve_factory_receiver(source, caller, call);
    }
    return resolve_direct(source, caller, call);
  }

private:
  [[nodiscard]] CallResolution resolve_direct(const SourceFile &source, const Function &caller,
                                               const Call &call) const {
    if (source.language == "cpp") {
      const bool template_id = call.cpp_name != 0 && call.callee.find('<') != std::string::npos;
      if (auto method = cpp_.resolve(source, caller, call)) {
        if (template_id && method->function && !method->function->cpp_template) {
          return unsupported;
        }
        return *method;
      }
      if (call.supported && call.cpp_name != 0 && call.cpp_name <= source.cpp_call_names.size()) {
        const auto &name = source.cpp_call_names[call.cpp_name - 1];
        const auto normalized = resolve(source, caller, name, true);
        // A namespace using-declaration may introduce a competing overload.
        // Never replace an existing local match with an unrelated target.
        if (template_id) {
          if (normalized.function && !normalized.function->cpp_template) {
            return unsupported;
          }
        } else {
          const auto direct = resolve(source, caller, call.callee, true);
          if (direct.function != nullptr || std::string_view(direct.status) == "ambiguous") {
            return normalized.function == direct.function ? direct : ambiguous;
          }
        }
        return normalized;
      }
    }
    if (call.receiver != 0 && (source.language == "python" || ecmascript(source.language))) {
      if (caller.scope.empty() || call.receiver > source.receiver_types.size()) {
        return unsupported;
      }
      if (source.language == "python" &&
          subclassed_.count({source.path, caller.scope.substr(0, caller.scope.find('@'))})) {
        return unsupported;
      }
      const auto &name = source.receiver_types[call.receiver - 1];
      auto method = resolve_match(find(script_members_, Member{source.path, caller.scope, name}));
      method.bound_receiver = method.function != nullptr && source.language == "python";
      return method;
    }
    if (source.language == "java") {
      const auto names = name_parts(call.callee, ".");
      if (!call.supported || names.empty()) {
        return unsupported;
      }
      return java_.resolve(source, caller, call, names);
    }
    if (source.language == "csharp") {
      return csharp_.resolve(caller, call);
    }
    return resolve(source, caller, call.callee, call.supported);
  }

  [[nodiscard]] CallResolution resolve(const SourceFile &source, const Function &caller,
                                   std::string_view callee, bool supported) const {
    if (!supported) {
      return unsupported;
    }
    callee = trim(callee);
    while (callee.size() >= 2 && callee.front() == '(' && callee.back() == ')') {
      callee = trim(callee.substr(1, callee.size() - 2));
    }
    if (source.language == "ruby") {
      return resolve_ruby(source, caller, callee);
    }
    auto names =
        name_parts(callee, c_family(source.language) || source.language == "rust" ? "::" : ".");
    if (names.empty()) {
      return unsupported;
    }
    if (source.language == "python" || ecmascript(source.language)) {
      return resolve_script(source, names, {});
    }
    if (source.language == "rust") {
      return resolve_rust(source, caller, std::move(names));
    }
    if (source.language == "go") {
      return resolve_go(source, names);
    }
    if (c_family(source.language)) {
      return resolve_c(source, caller, std::move(names));
    }
    return unsupported;
  }

  // An auto binding stores the initializer's exact byte range. Look it up
  // among the enclosing function's source-ordered calls, even in argument-only
  // queries that skip the zero-argument factory when visiting links.
  [[nodiscard]] CallResolution resolve_factory_receiver(const SourceFile &source,
                                                        const Function &caller,
                                                        const Call &call) const {
    const auto site = *call.cpp_receiver_initializer;
    if (site.end_offset > call.offset || call.cpp_name == 0 ||
        call.cpp_name > source.cpp_call_names.size()) {
      return unsupported;
    }
    auto factory = std::lower_bound(caller.calls.begin(), caller.calls.end(), site.offset,
                                    [](const Call &item, ByteOffset start) {
                                      return item.offset < start;
                                    });
    for (; factory != caller.calls.end() && factory->offset == site.offset; ++factory) {
      if (factory->end_offset == site.end_offset) {
        break;
      }
    }
    // Limit this proof to direct, zero-argument factories. No recursive
    // deduction or argument-dependent lookup is needed for these calls.
    if (factory == caller.calls.end() || factory->offset != site.offset ||
        factory->cpp_receiver_initializer || !factory->arguments.empty() ||
        (factory->callee.compare(0, 2, "::") != 0 && cpp_.imports_names(source, caller.scope))) {
      return unsupported;
    }
    auto [entry, added] = cpp_initializers_.try_emplace(&*factory);
    if (added) {
      entry->second = resolve_direct(source, caller, *factory);
    }
    const auto &target = entry->second;
    if (!target.function) {
      return unsupported;
    }
    const auto owner = cpp_factories_.find(target.function);
    const auto &result = target.function->cpp_return_type;
    if (owner == cpp_factories_.end() || result.pointer != call.cpp_receiver_pointer) {
      return unsupported;
    }
    // Resolve a relative return type where the factory declared it. The
    // caller can have an entirely different class with the same spelling.
    const auto &file = *owner->second;
    if (&source == &file && !cpp_.is_member(file, *target.function) &&
        std::tie(target.function->line, target.function->column) >
            std::tie(factory->line, factory->column)) {
      return unsupported;
    }
    return cpp_.resolve_typed(source, file, result.scope, file.receiver_types[result.owner - 1],
                              source.cpp_call_names[call.cpp_name - 1]);
  }

  using Symbols = std::pair<std::string_view, std::string>;
  using Member = std::tuple<std::string_view, std::string_view, std::string_view>;
  using Shared = std::tuple<std::string, std::string, std::string>;
  using Visited = std::set<Symbols>;

  void index(const SourceFile &file, const RustRoots &rust_roots,
             const std::function<bool()> &cancelled) {
    if (file.language == "java" || file.language == "csharp") {
      return;
    }
    Location location;
    if (file.language == "rust") {
      location = rust_location(repository_path(file.path), rust_roots);
    } else if (file.language == "go") {
      location.group = directory(repository_path(file.path));
      if (!file.package.empty()) {
        location.prefix.push_back(file.package);
        go_packages_[location.group].insert(file.package);
      }
    } else if (file.language == "python") {
      const fs::path path(repository_path(file.path));
      if (path.extension() == ".py") {
        auto module = path_parts(path.stem() == "__init__" ? path.parent_path()
                                                           : fs::path(path).replace_extension());
        add_candidate(python_modules_[module], &file);
        if (!module.empty() && module.front() == "src") {
          module.erase(module.begin());
          add_candidate(python_src_modules_[module], &file);
        }
      }
    }
    if (file.language == "rust" || file.language == "go") {
      locations_.emplace(&file, location);
    }
    for (const auto &binding : file.imports) {
      detail::check_cancelled(cancelled);
      add_candidate(imports_[{file.path, binding.local}], &binding);
    }
    for (const auto &function : file.functions) {
      detail::check_cancelled(cancelled);
      if (function.member && (file.language == "python" || ecmascript(file.language))) {
        add_candidate(script_members_[{file.path, function.scope, function.name}], &function);
        continue;
      }
      const bool cpp_method = file.language == "cpp" && cpp_.is_member(file, function);
      const auto type = function.cpp_return_type.owner;
      if (file.language == "cpp" && type != 0 && type <= file.receiver_types.size() &&
          !function.cpp_template) {
        const auto name = function.scope.empty() ? function.name
                                                 : function.scope + "::" + function.name;
        if (cpp_method || !cpp_prototypes_.count(name)) {
          cpp_factories_.emplace(&function, &file);
        }
      }
      if (!function.eligible || cpp_method) {
        continue;
      }
      if (file.language == "ruby") {
        if (function.scope.empty()) {
          add_candidate(local_[{file.path, function.name}], &function);
        } else {
          add_candidate(shared_[{file.language, {}, function.scope + function.name}], &function);
        }
        continue;
      }
      auto scope = location.prefix;
      const auto inner = name_parts(function.scope, "::");
      scope.insert(scope.end(), inner.begin(), inner.end());
      auto name = qualified(scope, {function.name});
      add_candidate(local_[{file.path, name}], &function);
      const bool owned_rust_module = file.language == "rust" && !location.group.empty();
      if (!function.file_local && (c_family(file.language) || owned_rust_module ||
                                   (file.language == "go" && !file.package.empty()))) {
        add_candidate(shared_[{file.language, location.group, std::move(name)}], &function);
      }
      for (const auto &exported : function.exports) {
        add_candidate(exports_[{file.path, exported}], &function);
      }
    }
  }

  [[nodiscard]] Candidates<Function> lookup(const SourceFile &source, const std::string &directory,
                                            const std::string &name, bool same_file = true) const {
    const auto shared = find(shared_, Shared{source.language, directory, name});
    if (same_file) {
      const auto local = find(local_, Symbols{source.path, name});
      if (local.value != nullptr) {
        if (source.language == "cpp" && !local.value->file_local && shared.ambiguous) {
          return shared;
        }
        return local;
      }
    }
    return shared;
  }

  [[nodiscard]] CallResolution resolve_ruby(const SourceFile &source, const Function &caller,
                                        std::string_view callee) const {
    const auto scoped = [&](const std::string &name) {
      return find(shared_, Shared{source.language, {}, name});
    };
    const auto dot = callee.rfind('.');
    const auto colon = callee.rfind("::");
    const auto separator = dot != std::string_view::npos ? dot : colon;
    if (separator == std::string_view::npos) {
      return resolve_match(caller.scope.empty()
                               ? find(local_, Symbols{source.path, std::string(callee)})
                               : scoped(caller.scope + std::string(callee)));
    }
    auto receiver = trim(callee.substr(0, separator));
    if (dot != std::string_view::npos && !receiver.empty() && receiver.back() == '&') {
      receiver = trim(receiver.substr(0, receiver.size() - 1));
    }
    const auto name = std::string(trim(callee.substr(separator + (dot == separator ? 1 : 2))));
    if (receiver == "self") {
      return resolve_match(caller.scope.empty() ? find(local_, Symbols{source.path, name})
                                                : scoped(caller.scope + name));
    }
    auto owner = name_parts(receiver, "::");
    if (owner.empty()) {
      return unsupported;
    }
    const auto key = qualified({}, owner) + "." + name;
    auto matches = scoped(key);
    if (!owner.front().empty() && !caller.scope.empty()) {
      const auto local = scoped(caller.scope.substr(0, caller.scope.size() - 1) + "::" + key);
      if (local.value != nullptr) {
        add_candidate(matches, local.value);
        matches.ambiguous = matches.ambiguous || local.ambiguous;
      }
    }
    return resolve_match(matches);
  }

  [[nodiscard]] CallResolution resolve_c(const SourceFile &source, const Function &caller,
                                     Names names) const {
    if (names.front().empty()) {
      names.erase(names.begin());
      return resolve_match(lookup(source, {}, qualified({}, names)));
    }
    auto scope = name_parts(caller.scope, "::");
    while (true) {
      const auto matches = lookup(source, {}, qualified(scope, names));
      if (matches.value != nullptr || scope.empty()) {
        return resolve_match(matches);
      }
      scope.pop_back();
    }
  }

  [[nodiscard]] CallResolution resolve_rust(const SourceFile &source, const Function &caller,
                                        Names names) const {
    const auto scope = name_parts(caller.scope, "::");
    const auto &location = locations_.at(&source);
    auto prefix = location.prefix;
    prefix.insert(prefix.end(), scope.begin(), scope.end());
    const auto import =
        scope.empty() ? find(imports_, Symbols{source.path, names.front()}) : Candidates<Import>{};
    if (import.ambiguous) {
      return ambiguous;
    }
    const bool unqualified = names.size() == 1 && import.value == nullptr;
    if (import.value != nullptr) {
      auto imported = name_parts(import.value->module, "::");
      if (!import.value->member.empty()) {
        imported.push_back(import.value->member);
      }
      imported.insert(imported.end(), names.begin() + 1, names.end());
      names = std::move(imported);
    }
    if (names.empty() || names.front().empty() || names.front() == "Self") {
      return unsupported;
    }
    if (names.front() == "crate" || names.front() == "self") {
      if (names.front() == "crate") {
        prefix.clear();
      }
      names.erase(names.begin());
    } else {
      while (!names.empty() && names.front() == "super") {
        if (prefix.empty()) {
          return {};
        }
        prefix.pop_back();
        names.erase(names.begin());
      }
    }
    if (names.empty()) {
      return {};
    }
    const auto name = qualified(prefix, names);
    if (unqualified || location.group.empty()) {
      return resolve_match(find(local_, Symbols{source.path, name}));
    }
    return resolve_match(lookup(source, location.group, name));
  }

  [[nodiscard]] CallResolution resolve_go(const SourceFile &source, const Names &names) const {
    const auto &location = locations_.at(&source);
    if (names.size() == 1) {
      const auto name = qualified(location.prefix, names);
      return resolve_match(lookup(source, location.group, name));
    }
    const auto import = find(imports_, Symbols{source.path, names.front()});
    if (import.ambiguous) {
      return ambiguous;
    }
    if (names.size() != 2 || import.value == nullptr) {
      return unsupported;
    }
    const auto &module = import.value->module;
    if (module.compare(0, 2, "./") != 0 && module.compare(0, 3, "../") != 0) {
      return {};
    }
    const auto path = repository_path(fs::path(location.group) / module);
    if (!inside_repository(path) ||
        std::isupper(static_cast<unsigned char>(names.back().front())) == 0) {
      return {};
    }
    const auto packages = go_packages_.find(path);
    if (packages == go_packages_.end()) {
      return {};
    }
    if (packages->second.size() != 1) {
      return ambiguous;
    }
    const auto name = qualified({*packages->second.begin()}, {names.back()});
    return resolve_match(lookup(source, path, name, false));
  }

  [[nodiscard]] Candidates<SourceFile> python_module(const SourceFile &source,
                                                     std::string_view specifier) const {
    const auto level = specifier.find_first_not_of('.');
    const auto dots = level == std::string_view::npos ? specifier.size() : level;
    auto names = name_parts(specifier.substr(dots), ".");
    if (names.empty() && dots != specifier.size()) {
      return {};
    }
    if (dots != 0) {
      auto parent = path_parts(fs::path(source.path).parent_path());
      if (dots > parent.size() + 1) {
        return {};
      }
      parent.resize(parent.size() + 1 - dots);
      parent.insert(parent.end(), names.begin(), names.end());
      return find(python_modules_, parent);
    }
    auto paths = find(python_modules_, names);
    const auto alternate = find(python_src_modules_, names);
    if (alternate.value != nullptr) {
      add_candidate(paths, alternate.value);
      paths.ambiguous = paths.ambiguous || alternate.ambiguous;
    }
    return paths;
  }

  [[nodiscard]] Candidates<SourceFile> js_module(const SourceFile &source,
                                                 const std::string &specifier) const {
    constexpr std::array<std::string_view, 8> extensions{".js", ".jsx", ".mjs", ".cjs",
                                                         ".ts", ".tsx", ".mts", ".cts"};
    Candidates<SourceFile> paths;
    if (specifier.compare(0, 2, "./") != 0 && specifier.compare(0, 3, "../") != 0) {
      return paths;
    }
    const fs::path base = repository_path(fs::path(source.path).parent_path() / specifier);
    if (!inside_repository(base)) {
      return paths;
    }
    const auto extension = base.extension().generic_string();
    const auto add_path = [&](const fs::path &path) {
      const auto *const target = find(files_, repository_path(path));
      if (target != nullptr && ecmascript(target->language)) {
        add_candidate(paths, target);
      }
    };
    if (std::find(extensions.begin(), extensions.end(), extension) != extensions.end()) {
      add_path(base);
      if (paths.value == nullptr && (source.language == "typescript" || source.language == "tsx")) {
        const auto stem = fs::path(base).replace_extension().generic_string();
        if (extension == ".js") {
          add_path(stem + ".ts");
          add_path(stem + ".tsx");
        } else if (extension == ".jsx") {
          add_path(stem + ".tsx");
        } else if (extension == ".mjs") {
          add_path(stem + ".mts");
        } else if (extension == ".cjs") {
          add_path(stem + ".cts");
        }
      }
    } else {
      for (const auto suffix : extensions) {
        add_path(base.generic_string() + std::string(suffix));
        add_path(base / ("index" + std::string(suffix)));
      }
    }
    return paths;
  }

  [[nodiscard]] CallResolution from_module(const SourceFile &source, const std::string &specifier,
                                       const Names &names, Visited visited) const {
    const auto paths = python_module(source, specifier);
    if (paths.ambiguous) {
      return ambiguous;
    }
    if (paths.value == nullptr) {
      return {};
    }
    return resolve_script(*paths.value, names, std::move(visited));
  }

  [[nodiscard]] CallResolution from_js_import(const SourceFile &source, const Import &binding,
                                          const Names &names) const {
    const auto [entry, inserted] = js_modules_.try_emplace(&binding);
    if (inserted) {
      entry->second = js_module(source, binding.module);
    }
    const auto paths = entry->second;
    if (paths.ambiguous) {
      return ambiguous;
    }
    if (paths.value == nullptr) {
      return {};
    }
    const auto count = names.size() - 1 + static_cast<std::size_t>(!binding.member.empty());
    if (count != 1) {
      return unsupported;
    }
    const auto &name = binding.member.empty() ? names.back() : binding.member;
    return resolve_match(find(exports_, Symbols{paths.value->path, name}));
  }

  [[nodiscard]] CallResolution resolve_script(const SourceFile &source, const Names &names,
                                          Visited visited) const {
    const Symbols symbol{source.path, names.front()};
    if (visited.size() >= 64) {
      return unsupported;
    }
    const auto local = find(local_, symbol);
    const auto import = find(imports_, symbol);
    if (local.ambiguous || import.ambiguous ||
        (local.value != nullptr && import.value != nullptr)) {
      return ambiguous;
    }
    if (local.value != nullptr) {
      return names.size() == 1 ? resolve_match(local) : unsupported;
    }
    if (import.value == nullptr) {
      return names.size() == 1 ? CallResolution{} : unsupported;
    }
    const auto &binding = *import.value;
    if (ecmascript(source.language)) {
      return names.size() == 1 && binding.member.empty() ? unsupported
                                                         : from_js_import(source, binding, names);
    }
    if (!visited.insert(symbol).second) {
      return unsupported;
    }
    Names rest(names.begin() + 1, names.end());
    if (binding.member.empty()) {
      if (source.language == "python") {
        const auto module = name_parts(binding.module, ".");
        if (module.size() > 1 && module.front() == binding.local) {
          const auto count = module.size() - 1;
          if (rest.size() <= count || !std::equal(module.begin() + 1, module.end(), rest.begin())) {
            return unsupported;
          }
          rest.erase(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(count));
        }
      }
      return rest.empty() ? unsupported
                          : from_module(source, binding.module, rest, std::move(visited));
    }
    if (source.language == "python" && !rest.empty()) {
      const auto parents = python_module(source, binding.module);
      if (parents.ambiguous) {
        return ambiguous;
      }
      const Symbols member{parents.value == nullptr ? std::string_view{} : parents.value->path,
                           binding.member};
      if (parents.value == nullptr ||
          (find(local_, member).value == nullptr && find(imports_, member).value == nullptr)) {
        const bool trailing_dot = !binding.module.empty() && binding.module.back() == '.';
        const auto module = binding.module + (trailing_dot ? "" : ".") + binding.member;
        return from_module(source, module, rest, std::move(visited));
      }
    }
    rest.insert(rest.begin(), binding.member);
    return from_module(source, binding.module, rest, std::move(visited));
  }

  CppResolver cpp_;
  std::set<std::string_view> cpp_prototypes_;
  std::unordered_map<const Function *, const SourceFile *> cpp_factories_;
  mutable std::unordered_map<const Call *, CallResolution> cpp_initializers_;
  JavaResolver java_;
  CSharpResolver csharp_;
  std::map<std::string, const SourceFile *> files_;
  std::map<const SourceFile *, Location> locations_;
  std::map<Names, Candidates<SourceFile>> python_modules_, python_src_modules_;
  std::map<std::string, std::set<std::string>> go_packages_;
  std::set<Symbols> subclassed_;
  std::map<Member, Candidates<Function>> script_members_;
  std::map<Symbols, Candidates<Function>> local_, exports_;
  std::map<Symbols, Candidates<Import>> imports_;
  std::map<Shared, Candidates<Function>> shared_;
  // Resolve a relative module path once per binding, including misses.
  mutable std::unordered_map<const Import *, Candidates<SourceFile>> js_modules_;
};

class Signature {
public:
  Signature(const Function &target, std::string_view language)
      : ruby_(language == "ruby"), count_positional_(ruby_ || language == "python"),
        named_(count_positional_ || language == "csharp") {
    for (const auto &parameter : target.parameters) {
      if (parameter.kind == BindingKind::positional || parameter.kind == BindingKind::positional_only) {
        positional_.emplace(parameter.position, &parameter);
      }
      if (named_ &&
          (parameter.kind == BindingKind::positional || parameter.kind == BindingKind::keyword_only)) {
        keywords_.emplace(parameter.name, &parameter);
      }
    }
  }

  std::vector<const Parameter *> bind(const Call &call, bool bound_receiver) const {
    std::vector<const Parameter *> parameters;
    parameters.reserve(call.arguments.size());
    std::unordered_map<const Parameter *, int> supplied;
    // An expanded Ruby hash may replace a written keyword argument.
    const bool expanded_keywords = ruby_ && std::any_of(
        call.arguments.begin(), call.arguments.end(), [](const Argument &argument) {
          return argument.kind == BindingKind::variadic_keyword ||
                 (argument.kind == BindingKind::variadic_positional && argument.text == "...");
        });
    bool expanded = false;
    int position = bound_receiver ? 1 : 0;
    for (const auto &argument : call.arguments) {
      const Parameter *parameter = nullptr;
      if (named_ && !expanded_keywords && argument.kind == BindingKind::keyword) {
        parameter = find(keywords_, argument_keyword(argument));
        if (bound_receiver && parameter != nullptr && parameter->position == 1) {
          parameter = nullptr;
        }
      } else if (argument.kind == BindingKind::variadic_positional) {
        expanded = true;
      } else if (argument.kind == BindingKind::positional && !expanded) {
        parameter = find(positional_, count_positional_ ? ++position : argument.position);
      }
      if (parameter != nullptr && named_) {
        ++supplied[parameter];
      }
      parameters.push_back(parameter);
    }
    if (named_) {
      for (auto &parameter : parameters) {
        if (parameter != nullptr && supplied[parameter] > 1) {
          parameter = nullptr;
        }
      }
    }
    return parameters;
  }

private:
  bool ruby_, count_positional_, named_;
  std::unordered_map<int, const Parameter *> positional_;
  std::unordered_map<std::string_view, const Parameter *> keywords_;
};
} // namespace

bool forwards_argument(const SourceFile &file, const Call &call) {
  if (file.language != "cpp" || !call.supported || call.arguments.size() != 1 ||
      call.arguments.front().kind != BindingKind::positional) {
    return false;
  }
  std::string_view name = call.cpp_name ? file.cpp_call_names.at(call.cpp_name - 1) : call.callee;
  if (name.substr(0, 2) == "::") {
    name.remove_prefix(2);
  }
  return name == "std::move" || name == "std::forward" || name == "std::as_const" ||
         name == "std::move_if_noexcept" || name == "std::forward_like";
}

void visit_flows(const Function &function, const FlowVisitor &visit,
                 const std::function<bool()> &cancelled, const ResultVisitor &results) {
  if (function.parameters.empty() || (function.calls.empty() &&
                                      (!results || function.returns.empty()))) {
    return;
  }
  struct Read {
    ByteOffset offset;
    const Identifiers *names;
    const Argument *argument;
    CallSite span;
  };
  std::vector<Read> reads;
  ResultSites sites;
  for (const auto &call : function.calls) {
    detail::check_cancelled(cancelled);
    if (results && !call.arguments.empty() && call.end_offset > call.offset) {
      sites.emplace(std::make_pair(call.offset, call.end_offset),
                    -1 - (&call - function.calls.data()));
    }
    for (const auto &argument : call.arguments) {
      const auto length = argument.original_text_length != 0
                              ? argument.original_text_length
                              : static_cast<ByteOffset>(argument.text.size());
      reads.push_back({argument.offset, &argument.identifiers, &argument,
                       {argument.offset, argument.offset + length}});
    }
  }
  if (results) {
    for (const auto &returned : function.returns) {
      reads.push_back({returned.offset, &returned.identifiers, nullptr,
                       returned.result_call.value_or(CallSite{})});
    }
  }
  std::stable_sort(reads.begin(), reads.end(), [](const auto &left, const auto &right) {
    return left.offset < right.offset;
  });

  AssignmentWalk walk(function);
  std::vector<const Assignment *> assignments;
  for (const auto &read : reads) {
    detail::check_cancelled(cancelled);
    walk.advance(read.offset, sites.empty() ? nullptr : &sites);
    auto origins = walk.bindings.origins(*read.names, read.offset);
    if (!sites.empty() && read.span.end_offset > read.span.offset) {
      const auto site = sites.find({read.span.offset, read.span.end_offset});
      if (site != sites.end()) {
        origins.emplace(site->second, 0);
      }
    }
    for (const auto &[position, alias] : origins) {
      walk.bindings.alias_assignments(alias, assignments);
      if (position < 0) {
        results(nullptr, &function.calls.at(-1 - position), read.argument, assignments);
      } else {
        const auto *parameter = walk.bindings.parameter(static_cast<int>(position));
        if (read.argument) {
          visit(*parameter, *read.argument, assignments);
        } else {
          results(parameter, nullptr, nullptr, assignments);
        }
      }
    }
  }
}

std::vector<Flow> flows(const Function &function) {
  std::vector<Flow> result;
  visit_flows(function, [&](const Parameter &parameter, const Argument &argument,
                            const std::vector<const Assignment *> &assignments) {
    Names via;
    via.reserve(assignments.size());
    for (const auto *assignment : assignments) {
      via.push_back(assignment->name);
    }
    result.push_back({&parameter, &argument, std::move(via)});
  });
  return result;
}

void resolve_parameter_uses(Function &function, const std::vector<ReferenceSite> &references,
                            const std::vector<Assignment> &shadow_declarations) {
  if (references.empty()) {
    return;
  }
  AssignmentWalk walk(function, shadow_declarations);
  // Call ranges are in source order, with outer calls preceding nested calls
  // at the same offset. The innermost call owns references in its arguments.
  struct EnclosingCall {
    std::size_t index;
    std::uint32_t prior_arguments;
  };
  std::vector<EnclosingCall> enclosing_calls;
  // Each walk numbers aliases from one. Preserve earlier IDs when callers
  // append another batch of reference sites to the same function.
  const auto alias_base = function.parameter_use_aliases.size();
  std::uint32_t last_alias = 0;
  std::size_t next_call = 0;
  // The parser limits source files to fewer than INT_MAX bytes, and each
  // recorded argument occupies source bytes in the file.
  std::uint32_t argument_count = 0;
  for (const auto &reference : references) {
    walk.advance(reference.offset);
    const auto *binding = walk.bindings.lookup(reference.name, reference.offset);
    if (binding == nullptr || (binding->formal == 0 && binding->origins.empty())) {
      continue;
    }
    while (!enclosing_calls.empty() &&
           function.calls[enclosing_calls.back().index].end_offset <= reference.offset) {
      enclosing_calls.pop_back();
    }
    while (next_call < function.calls.size() && function.calls[next_call].offset <= reference.offset) {
      const auto &call = function.calls[next_call];
      if (call.end_offset > reference.offset) {
        enclosing_calls.push_back({next_call, argument_count});
      }
      argument_count += static_cast<std::uint32_t>(call.arguments.size());
      ++next_call;
    }
    std::uint32_t site = 0;
    if (!enclosing_calls.empty()) {
      const auto &call = enclosing_calls.back();
      const auto &arguments = function.calls[call.index].arguments;
      const auto next = std::upper_bound(arguments.begin(), arguments.end(), reference.offset,
                                         [](std::size_t offset, const Argument &argument) {
                                           return offset < argument.offset;
                                         });
      if (next != arguments.begin()) {
        const auto argument = std::prev(next);
        if (reference.offset - argument->offset < argument->text.size()) {
          site = call.prior_arguments + 1 +
                 static_cast<std::uint32_t>(argument - arguments.begin());
        }
      }
    }
    const auto append = [&](int position, std::size_t alias) {
      const auto index = walk.bindings.parameter(position) - function.parameters.data();
      if (alias > std::numeric_limits<std::uint32_t>::max() - alias_base) {
        throw std::length_error("Too many parameter-use alias paths in one function.");
      }
      const auto alias_index = static_cast<std::uint32_t>(alias == 0 ? 0 : alias_base + alias);
      last_alias = std::max(last_alias, static_cast<std::uint32_t>(alias));
      function.parameter_uses.push_back({static_cast<std::uint32_t>(index), reference.line,
                                         reference.column, site, alias_index});
    };
    if (binding->formal != 0) {
      append(binding->formal, 0);
    }
    for (const auto &[position, alias] : binding->origins) {
      if (position != binding->formal) {
        append(position, alias);
      }
    }
  }
  walk.bindings.save_aliases(function, last_alias);
}

void visit_links(const std::vector<SourceFile> &files,
                 const std::function<void(const Link &)> &visit,
                 const CallTargetVisitor &target,
                 const std::function<bool()> &cancelled) {
  const Resolver resolver(files, cancelled);
  std::unordered_map<const Function *, Signature> signatures;
  for (const auto &file : files) {
    detail::check_cancelled(cancelled);
    for (const auto &caller : file.functions) {
      detail::check_cancelled(cancelled);
      for (const auto &call : caller.calls) {
        detail::check_cancelled(cancelled);
        if (call.arguments.empty() && !target) {
          continue;
        }
        const auto resolution = resolver.resolve(file, caller, call);
        if (target) {
          target(call, resolution);
        }
        if (!visit || call.arguments.empty()) {
          continue;
        }
        if (resolution.function == nullptr) {
          for (const auto &argument : call.arguments) {
            visit({&argument, nullptr, resolution.status});
          }
          continue;
        }
        const auto signature = signatures.try_emplace(resolution.function, *resolution.function,
                                                      file.language);
        const auto parameters = signature.first->second.bind(call, resolution.bound_receiver);
        for (std::size_t index = 0; index < call.arguments.size(); ++index) {
          const auto *parameter = parameters[index];
          visit(
              {&call.arguments[index], parameter, parameter != nullptr ? "resolved" : "unmapped"});
        }
      }
    }
  }
}

std::vector<Link> links(const std::vector<SourceFile> &files) {
  std::vector<Link> result;
  visit_links(files, [&](const Link &link) { result.push_back(link); });
  return result;
}
} // namespace sq
