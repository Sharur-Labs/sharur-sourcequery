#include "resolver_bridge.hpp"

// Experiment-only access to the real Resolver, which has no public call-level
// API. The experiment links this translation unit in place of native/flow.o.
#include "../../native/flow.cpp" // NOLINT(bugprone-suspicious-include)

namespace sq::experimental {
namespace {

void record_exact_module_evidence(Explanation &explanation, const std::vector<SourceFile> &files,
                                  const SourceFile &source, const Import &binding) {
  // For a relative, explicit .js import from JavaScript the production resolver
  // checks this one indexed path. Wider searches have no observable candidate
  // list here, so we do not attempt to explain their internal failure stage.
  const auto &specifier = binding.module;
  if (specifier.compare(0, 2, "./") != 0 && specifier.compare(0, 3, "../") != 0) {
    return;
  }
  const fs::path path = repository_path(fs::path(source.path).parent_path() / specifier);
  if (path.extension() != ".js" || !inside_repository(path)) {
    return;
  }
  explanation.examined_module = path.generic_string();
  const auto indexed = std::find_if(files.begin(), files.end(), [&](const auto &file) {
    return repository_path(file.path) == explanation.examined_module && ecmascript(file.language);
  });
  if (indexed == files.end()) {
    explanation.stage = "module lookup";
    explanation.reason = "The exact relative .js module is absent from the source index.";
  } else {
    explanation.stage = "export lookup";
    explanation.reason = "The module is indexed, but the resolver found no eligible export target.";
    explanation.examined_module_has_errors = indexed->has_errors;
  }
}

} // namespace

Explanation explain(const std::vector<SourceFile> &files, CallSite site) {
  const Resolver resolver(files);
  const auto observed = resolver.resolve(site.file, site.caller, site.call);
  Explanation result{observed.status,
                     "static lookup",
                     "The resolver found no unique target.",
                     {},
                     nullptr,
                     {},
                     false,
                     nullptr,
                     observed.function};

  auto spelling = trim(site.call.callee);
  while (spelling.size() >= 2 && spelling.front() == '(' && spelling.back() == ')') {
    spelling = trim(spelling.substr(1, spelling.size() - 2));
  }
  const auto names = name_parts(spelling, ".");
  if (!names.empty()) {
    for (const auto &binding : site.file.imports) {
      if (binding.local == names.front()) {
        result.file_imports.push_back(&binding);
      }
    }
  }

  if (!site.call.supported) {
    result.stage = "call support";
    result.reason =
        "The parser marked the call unsupported; the model does not record a specific cause.";
    if (!names.empty() && !result.file_imports.empty()) {
      const auto parameter =
          std::find_if(site.caller.parameters.begin(), site.caller.parameters.end(),
                       [&](const auto &item) { return item.name == names.front(); });
      if (parameter != site.caller.parameters.end()) {
        result.shadowing_parameter = &*parameter;
        result.reason = "A caller parameter with the same name shadows the file import.";
      } else if (std::any_of(site.caller.assignments.begin(), site.caller.assignments.end(),
                             [&](const auto &item) { return item.name == names.front(); })) {
        result.reason = "The parser marked the call unsupported and recorded a same-name "
                        "assignment in the caller; precise shadowing at this site is unknown.";
      }
    }
  } else if (names.empty()) {
    result.stage = "callee spelling";
    result.reason = "The resolver did not recognize a statically named callee.";
  } else if (result.target != nullptr) {
    result.stage = "function target";
    result.reason = "The static resolver selected one function.";
    for (const auto &file : files) {
      if (std::any_of(file.functions.begin(), file.functions.end(),
                      [&](const auto &function) { return &function == result.target; })) {
        result.target_file = &file;
        break;
      }
    }
  } else if (result.status == "ambiguous") {
    result.reason = "The resolver reported ambiguity; it did not expose a complete candidate list.";
  } else if (result.status == "unresolved" && result.file_imports.size() == 1 &&
             names.size() == 1 && !result.file_imports.front()->member.empty()) {
    record_exact_module_evidence(result, files, site.file, *result.file_imports.front());
  }
  return result;
}

} // namespace sq::experimental
