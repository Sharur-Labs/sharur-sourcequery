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
  [[nodiscard]] std::optional<CallResolution> resolve(const SourceFile &source,
                                                     const Function &caller,
                                                     const Call &call) const;

private:
  struct Method {
    const Function *definition = nullptr;
    bool ambiguous = false;
    bool blocked = false;
    bool static_member = false;
  };

  struct Owner {
    std::map<std::string_view, Method> methods;
    bool blocked = false;
  };

  using Owners = std::map<std::string_view, Owner>;
  using Scopes = std::set<std::string_view>;

  struct Symbols {
    Owners owners;
    Scopes scopes;
  };

  [[nodiscard]] const Owner *local_owner(const SourceFile &source,
                                         std::string_view name) const;
  [[nodiscard]] const Owner *shared_owner(std::string_view name) const;
  [[nodiscard]] std::string qualify(const SourceFile &source, std::string_view scope,
                                    std::string_view name) const;
  [[nodiscard]] std::optional<CallResolution> select(const SourceFile &source,
                                                    std::string_view owner,
                                                    std::string_view member,
                                                    bool implicit, bool static_only) const;

  Symbols shared_;
  std::map<const SourceFile *, Symbols> local_;
};
} // namespace sq
