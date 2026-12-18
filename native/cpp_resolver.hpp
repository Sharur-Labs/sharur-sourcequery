#pragma once

#include "flow.hpp"

#include <map>
#include <set>

namespace sq {
class CppResolver {
public:
  explicit CppResolver(const std::vector<SourceFile> &files,
                       const std::function<bool()> &cancelled = {});
  [[nodiscard]] bool is_member(const SourceFile &source, const Function &function) const;
  [[nodiscard]] bool imports_names(const SourceFile &source, std::string_view scope) const;
  [[nodiscard]] std::optional<CallResolution> resolve(const SourceFile &source,
                                                     const Function &caller,
                                                     const Call &call) const;
  [[nodiscard]] CallResolution resolve_typed(const SourceFile &call_source,
                                             const SourceFile &type_source,
                                             std::string_view scope, std::string_view type,
                                             std::string_view member) const;

private:
  struct Method {
    const Function *definition = nullptr;
    bool ambiguous = false;
    bool blocked = false;
    bool static_member = false;
  };

  struct Field {
    const CppField *declaration;
    const SourceFile *source;
  };

  struct Owner {
    std::map<std::string_view, Method> methods;
    std::map<std::string_view, Field> fields;
    std::vector<std::string_view> ancestor_scopes;
    std::set<std::string_view> using_members;
    bool blocked = false;
    bool unknown_bases = false;
    bool final_class = false;
  };

  using Owners = std::map<std::string_view, Owner>;
  using Scopes = std::set<std::string_view>;

  struct Symbols {
    Owners owners;
    Scopes scopes;
    Scopes imports_names;
  };

  [[nodiscard]] const Owner *local_owner(const SourceFile &source,
                                         std::string_view name) const;
  [[nodiscard]] const Owner *shared_owner(std::string_view name) const;
  [[nodiscard]] std::string qualify(const SourceFile &source, std::string_view scope,
                                    std::string_view name) const;
  [[nodiscard]] std::string typed_owner(const SourceFile &source, std::string_view scope,
                                       std::string_view type) const;
  [[nodiscard]] std::optional<CallResolution> select(const SourceFile &source,
                                                    std::string_view owner,
                                                    std::string_view member,
                                                    bool implicit, bool static_only) const;
  [[nodiscard]] CallResolution resolve_field(const SourceFile &source,
                                             const Function &caller,
                                             const CppFieldReceiver &receiver,
                                             std::string_view member,
                                             bool in_member, bool static_caller) const;

  Symbols shared_;
  std::map<const SourceFile *, Symbols> local_;
  Scopes aliases_;
};
} // namespace sq
