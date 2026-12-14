#pragma once

#include "model.hpp"

#include <string_view>
#include <vector>

namespace sq::experimental {

struct CallSite {
  const SourceFile &file;
  const Function &caller;
  const Call &call;
};

struct Explanation {
  std::string_view status;
  std::string_view stage;
  std::string_view reason;
  std::vector<const Import *> file_imports;
  const Parameter *shadowing_parameter = nullptr;
  std::string examined_module;
  bool examined_module_has_errors = false;
  const SourceFile *target_file = nullptr;
  const Function *target = nullptr;
};

// Returned pointers refer to the input model. No argument binding is performed.
Explanation explain(const std::vector<SourceFile> &files, CallSite site);

} // namespace sq::experimental
