#include "refresh_selection.hpp"

#include <cassert>
#include <utility>

using namespace sq::gui;

namespace {

Workspace project() {
  const Location first{QStringLiteral("flow.cpp"), 2, 5};
  const Location second{first.path, 8, 5};
  const Location namesake{QStringLiteral("other.cpp"), 8, 5};
  const auto name = QStringLiteral("forward");
  const auto value = QStringLiteral("value");
  Workspace workspace;
  workspace.root = QStringLiteral("/project");
  workspace.generation = 1;
  workspace.files = {
      {first.path,
       QStringLiteral("cpp"),
       {{name, first, {{value, name, first, 1}}},
        {name, second, {{QStringLiteral("input"), name, second, 1}, {value, name, second, 2}}}},
       {}},
      {namesake.path,
       QStringLiteral("cpp"),
       {{name, namesake, {{value, name, namesake, 1}}}},
       {}}};
  return workspace;
}

RefreshSelection selection(const Workspace &workspace) {
  return {workspace.files[0].functions[1].location, 0, 1, 1};
}

void preservesExactSelections() {
  const auto old = project();
  auto updated = old;
  updated.generation = 2;
  auto &overload = updated.files[0].functions[1];
  std::swap(overload.parameters[0], overload.parameters[1]);
  std::swap(updated.files[0].functions[0], updated.files[0].functions[1]);
  std::swap(updated.files[0], updated.files[1]);
  const auto result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.explorer && result.explorer->path == QStringLiteral("flow.cpp"));
  assert(result.explorer->line == 8 && result.explorer->column == 5);
  assert(result.traceFile == 1 && result.traceFunction == 0 && result.traceParameter == 0);
  assert(!result.explorerStale && !result.traceStale);

  const auto file = restoreRefreshSelection(old, updated, {{Location{QStringLiteral("flow.cpp"), 0, 0}}, 0});
  assert(file.explorer && file.explorer->line == 0 && file.explorer->column == 0);
  assert(file.traceFile == 1 && file.traceFunction == -1 && file.traceParameter == -1);
  assert(!file.explorerStale && !file.traceStale);
}

void marksMovedAndRenamedFunctionsStale() {
  const auto old = project();
  auto updated = old;
  updated.files[0].functions[1].location.line = 9;
  auto result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.explorerStale && !result.explorer);
  assert(result.traceStale && result.traceFile == 0 && result.traceFunction == -1 && result.traceParameter == -1);

  updated = old;
  updated.files[0].functions[1].name = QStringLiteral("replaced");
  result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.explorerStale && result.traceStale && result.traceFunction == -1);

  updated = old;
  updated.files.erase(updated.files.begin());
  result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.explorerStale && result.traceStale && result.traceFile == -1);
}

void rejectsAmbiguousFunctions() {
  const auto old = project();
  auto updated = old;
  updated.files[0].functions[0].location = updated.files[0].functions[1].location;
  auto result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.explorerStale && result.traceStale && result.traceFunction == -1);

  updated.files[0].functions.pop_back();
  result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.explorerStale && result.traceStale && result.traceFunction == -1);

  auto indistinguishable = old;
  auto &namesake = indistinguishable.files[0].functions[0];
  namesake.parameters = indistinguishable.files[0].functions[1].parameters;
  for (auto &parameter : namesake.parameters) {
    parameter.location = namesake.location;
  }
  indistinguishable.files[0].digest = QByteArrayLiteral("before");
  updated = indistinguishable;
  result = restoreRefreshSelection(indistinguishable, updated, selection(indistinguishable));
  assert(result.explorer && !result.explorerStale && !result.traceStale);

  updated.files[0].digest = QByteArrayLiteral("after");
  result = restoreRefreshSelection(indistinguishable, updated, selection(indistinguishable));
  assert(result.explorerStale && result.traceStale && result.traceFunction == -1);

  updated = indistinguishable;
  updated.files[0].functions.erase(updated.files[0].functions.begin());
  result = restoreRefreshSelection(indistinguishable, updated, selection(indistinguishable));
  assert(result.explorerStale && result.traceStale && result.traceFunction == -1);
}

void requiresFullParameterIdentity() {
  const auto old = project();
  auto updated = old;
  auto &parameter = updated.files[0].functions[1].parameters[1];
  parameter.position = 3;
  auto result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.explorer && !result.explorerStale);
  assert(result.traceStale && result.traceFunction == 1 && result.traceParameter == -1);

  parameter = old.files[0].functions[1].parameters[1];
  parameter.function = QStringLiteral("other");
  result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.traceStale && result.traceFunction == 1 && result.traceParameter == -1);

  parameter = old.files[0].functions[1].parameters[1];
  ++parameter.location.column;
  result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.traceStale && result.traceFunction == 1 && result.traceParameter == -1);

  parameter = old.files[0].functions[1].parameters[1];
  updated.files[0].functions[1].parameters.push_back(parameter);
  result = restoreRefreshSelection(old, updated, selection(old));
  assert(result.traceStale && result.traceFunction == 1 && result.traceParameter == -1);
}

void resetsOnRootChange() {
  const auto old = project();
  auto updated = old;
  updated.root = QStringLiteral("/elsewhere");
  const auto result = restoreRefreshSelection(old, updated, selection(old));
  assert(!result.explorer && !result.explorerStale && !result.traceStale);
  assert(result.traceFile == -1 && result.traceFunction == -1 && result.traceParameter == -1);
}

} // namespace

int main() {
  preservesExactSelections();
  marksMovedAndRenamedFunctionsStale();
  rejectsAmbiguousFunctions();
  requiresFullParameterIdentity();
  resetsOnRootChange();
}
