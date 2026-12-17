#pragma once

#include "model.hpp"

#include <functional>
#include <string_view>

namespace sq {
// Resolvers point into the indexed source files. A missing target retains
// its reason so TRACE can distinguish ambiguity from unsupported dispatch.
struct CallResolution {
  const Function *function = nullptr;
  const char *status = "unresolved";
  bool bound_receiver = false; // Python instance supplies the first formal
};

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
// The alias chain is in origin-to-argument order and valid during the callback.
using FlowVisitor = std::function<void(const Parameter &, const Argument &,
                                       const std::vector<const Assignment *> &)>;
// Exactly one producer is set. A null consumer denotes a return from this
// function. These edges are separate from the direct argument flows.
using ResultVisitor = std::function<void(const Parameter *, const Call *, const Argument *,
                                         const std::vector<const Assignment *> &)>;
void visit_flows(const Function &function, const FlowVisitor &visit,
                 const std::function<bool()> &cancelled = {}, const ResultVisitor &results = {});
// A single argument supplies the result even without an indexed library body.
bool forwards_argument(const SourceFile &file, const Call &call);
struct ReferenceSite {
  std::string_view name;
  ByteOffset offset;
  int line, column;
};
// References are in source order and borrow the source text only for this call.
void resolve_parameter_uses(Function &function, const std::vector<ReferenceSite> &references,
                            const std::vector<Assignment> &shadow_declarations);
// One callback per argument, in file/function/call/argument vector order.
// The Link itself is valid only for the duration of the callback.
// Optional per-call observation runs once in the same order, including calls
// without arguments, and reports the resolution before argument binding.
// Pass an empty argument visitor to skip signature binding for graph-only work.
using CallTargetVisitor = std::function<void(const Call &, const CallResolution &)>;
void visit_links(const std::vector<SourceFile> &files,
                 const std::function<void(const Link &)> &visit,
                 const CallTargetVisitor &target = {},
                 const std::function<bool()> &cancelled = {});
std::vector<Link> links(const std::vector<SourceFile> &files);
} // namespace sq
