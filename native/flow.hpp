#pragma once

#include "model.hpp"

namespace sq {
struct Flow {
  const Parameter *parameter;
  const Argument *argument;
  Names via;
};
struct Link {
  const Argument *argument;
  const Parameter *target; // null unless resolved
  std::string status;
};
// Returned pointers belong to the unmodified input records.
std::vector<Flow> flows(const Function &function);
std::vector<Link> links(const std::vector<SourceFile> &files);
} // namespace sq
