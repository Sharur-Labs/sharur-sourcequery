#pragma once

#include "model.hpp"

#include <map>
#include <tree_sitter/api.h>

namespace sq {

void extract_java(SourceFile &file, TSNode root, std::string_view source);

struct JavaResolution {
  const Function *function = nullptr;
  const char *status = "unresolved";
};

class JavaResolver {
public:
  explicit JavaResolver(const std::vector<SourceFile> &files);
  [[nodiscard]] JavaResolution resolve(const SourceFile &source, const Function &caller,
                                       const Call &call, const Names &names) const;

private:
  using Methods = std::map<std::string, std::vector<const Function *>, std::less<>>;
  using Declarations = std::map<const SourceFile *, Methods>;

  [[nodiscard]] static JavaResolution match(const Methods &methods, std::string_view name,
                                            std::size_t arity, bool static_only, bool same_file);
  [[nodiscard]] static JavaResolution static_match(const Declarations &types,
                                                   const SourceFile &source, std::string_view name,
                                                   std::size_t arity);

  [[nodiscard]] JavaResolution resolve_static(const SourceFile &source, std::string scope,
                                              const Names &names, std::size_t arity) const;

  std::map<std::string, Declarations, std::less<>> types_;
};

} // namespace sq
