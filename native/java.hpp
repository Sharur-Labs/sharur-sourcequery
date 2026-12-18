#pragma once

#include "flow.hpp"

#include <map>

namespace sq {

class JavaResolver {
public:
  explicit JavaResolver(const std::vector<SourceFile> &files,
                        const std::function<bool()> &cancelled = {});
  [[nodiscard]] CallResolution resolve(const SourceFile &source, const Function &caller,
                                       const Call &call, const Names &names) const;

private:
  using Methods = std::map<std::string, std::vector<const Function *>, std::less<>>;
  using Declarations = std::map<const SourceFile *, Methods>;

  [[nodiscard]] static CallResolution match(const Methods &methods, std::string_view name,
                                            std::size_t arity, bool static_only, bool same_file);
  [[nodiscard]] static CallResolution static_match(const Declarations &types,
                                                   const SourceFile &source, std::string_view name,
                                                   std::size_t arity);

  [[nodiscard]] CallResolution resolve_static(const SourceFile &source, std::string scope,
                                              const Names &names, std::size_t arity) const;

  std::map<std::string, Declarations, std::less<>> types_;
};

} // namespace sq
