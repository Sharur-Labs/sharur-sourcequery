#pragma once

#include "flow.hpp"

#include <map>
#include <utility>

namespace sq {
class CSharpResolver {
public:
  explicit CSharpResolver(const std::vector<SourceFile> &files,
                          const std::function<bool()> &cancelled = {});
  [[nodiscard]] CallResolution resolve(const Function &caller, const Call &call) const;

private:
  using Method = std::pair<std::string, std::string>;
  std::map<Method, std::vector<const Function *>> methods_;
};
} // namespace sq
