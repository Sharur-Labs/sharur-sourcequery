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
  struct Target {
    const SourceFile *file;
    const Function *function;
  };
  using Methods = std::map<std::string, std::vector<Target>, std::less<>>;

  [[nodiscard]] JavaResolution match(const SourceFile &source, const Methods &methods,
                                     std::string_view name, std::size_t arity,
                                     bool static_only) const;

  std::map<std::string, Methods, std::less<>> types_;
};

} // namespace sq
