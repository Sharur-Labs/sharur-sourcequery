#pragma once

#include "model.hpp"

#include <functional>
#include <string_view>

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
struct ReferenceSite {
  std::string_view name;
  std::size_t offset;
  int line, column;
};
// References are in source order and borrow the source text only for this call.
void resolve_parameter_uses(Function &function, const std::vector<ReferenceSite> &references,
                            const std::vector<Assignment> &shadow_declarations);
// One callback per argument, in file/function/call/argument vector order.
// The Link itself is valid only for the duration of the callback.
// Optional per-call observation runs once in the same order, including calls
// without arguments. A missing or ambiguous target is reported as nullptr.
using CallTargetVisitor = std::function<void(const Call &, const Function *)>;
void visit_links(const std::vector<SourceFile> &files,
                 const std::function<void(const Link &)> &visit,
                 const CallTargetVisitor &target = {});
std::vector<Link> links(const std::vector<SourceFile> &files);
} // namespace sq
