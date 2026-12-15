#pragma once

#include "model.hpp"

#include <map>
#include <utility>

namespace sq {
struct CSharpCallResolution {
  const Function *function = nullptr;
  const char *status = "unresolved";
};

class CSharpResolver {
public:
  explicit CSharpResolver(const std::vector<SourceFile> &files);
  [[nodiscard]] CSharpCallResolution resolve(const Function &caller, const Call &call) const;

private:
  using Method = std::pair<std::string, std::string>;
  std::map<Method, std::vector<const Function *>> methods_;
};
} // namespace sq
