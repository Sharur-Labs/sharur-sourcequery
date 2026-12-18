#include "refresh_selection.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace sq::gui {
namespace {

template <typename T, typename Predicate>
int uniqueIndex(const std::vector<T> &rows, Predicate matches) {
  int result = -1;
  for (std::size_t index = 0; index < rows.size(); ++index) {
    if (matches(rows[index])) {
      if (result >= 0 || index > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return -1;
      }
      result = static_cast<int>(index);
    }
  }
  return result;
}

template <typename T>
const T *rowAt(const std::vector<T> &rows, int index) {
  if (index < 0 || static_cast<std::size_t>(index) >= rows.size()) {
    return nullptr;
  }
  return &rows[static_cast<std::size_t>(index)];
}

int fileIndex(const Workspace &workspace, const QString &path) {
  return uniqueIndex(workspace.files, [&](const File &file) { return file.path == path; });
}

bool sameLocation(const Location &left, const Location &right) {
  return left.path == right.path && left.line == right.line && left.column == right.column;
}

int functionIndex(const File &file, const Location &location) {
  return uniqueIndex(file.functions,
                     [&](const Function &function) { return sameLocation(function.location, location); });
}

bool sameParameterSlot(const Parameter &left, const Parameter &right) {
  return left.name == right.name && left.position == right.position;
}

bool sameSignature(const Function &left, const Function &right) {
  return left.name == right.name &&
         std::is_permutation(left.parameters.begin(), left.parameters.end(),
                             right.parameters.begin(), right.parameters.end(), sameParameterSlot);
}

std::vector<std::pair<int, int>> signatureLocations(const File &file, const Function &function) {
  std::vector<std::pair<int, int>> locations;
  for (const auto &candidate : file.functions) {
    if (sameSignature(candidate, function)) {
      locations.emplace_back(candidate.location.line, candidate.location.column);
    }
  }
  std::sort(locations.begin(), locations.end());
  return locations;
}

int restoreFunction(const File &previous, const File &replacement, int index) {
  const auto *function = rowAt(previous.functions, index);
  if (!function || functionIndex(previous, function->location) != index) {
    return -1;
  }
  const int match = functionIndex(replacement, function->location);
  const auto *candidate = rowAt(replacement.functions, match);
  if (!candidate || candidate->name != function->name) {
    return -1;
  }

  // A namesake can occupy the exact coordinates left behind by a moved function.
  // Use the indexed parameters to detect that ambiguity when the name still matches.
  if (sameSignature(*function, *candidate)) {
    const auto locations = signatureLocations(previous, *function);
    // The index cannot distinguish same-signature overloads within an edited file.
    if (locations != signatureLocations(replacement, *candidate) ||
        (locations.size() > 1 && previous.digest != replacement.digest)) {
      return -1;
    }
  } else if (!signatureLocations(previous, *candidate).empty() ||
             !signatureLocations(replacement, *function).empty()) {
    return -1;
  }
  return match;
}

int parameterIndex(const Function &function, const Parameter &parameter) {
  return uniqueIndex(function.parameters, [&](const Parameter &candidate) {
    return sameParameterSlot(candidate, parameter) && candidate.function == parameter.function &&
           sameLocation(candidate.location, parameter.location);
  });
}

bool canRestoreExplorer(const Workspace &previous, const Workspace &replacement,
                        const Location &location) {
  const auto *oldFile = rowAt(previous.files, fileIndex(previous, location.path));
  const auto *newFile = rowAt(replacement.files, fileIndex(replacement, location.path));
  if (!oldFile || !newFile) {
    return false;
  }
  if (location.line == 0 && location.column == 0) {
    return true;
  }
  return restoreFunction(*oldFile, *newFile, functionIndex(*oldFile, location)) >= 0;
}

void restoreTrace(const Workspace &previous, const Workspace &replacement,
                  const RefreshSelection &selection, RefreshSelection &result) {
  if (selection.traceFile < 0) {
    return;
  }
  const auto *oldFile = rowAt(previous.files, selection.traceFile);
  if (!oldFile || fileIndex(previous, oldFile->path) != selection.traceFile) {
    result.traceStale = true;
    return;
  }

  result.traceFile = fileIndex(replacement, oldFile->path);
  if (result.traceFile < 0 || selection.traceFunction < 0) {
    result.traceStale = result.traceFile < 0;
    return;
  }

  const auto &newFile = replacement.files[static_cast<std::size_t>(result.traceFile)];
  result.traceFunction = restoreFunction(*oldFile, newFile, selection.traceFunction);
  if (result.traceFunction < 0 || selection.traceParameter < 0) {
    result.traceStale = result.traceFunction < 0;
    return;
  }

  const auto &oldFunction = oldFile->functions[static_cast<std::size_t>(selection.traceFunction)];
  const auto &newFunction = newFile.functions[static_cast<std::size_t>(result.traceFunction)];
  const auto *parameter = rowAt(oldFunction.parameters, selection.traceParameter);
  if (parameter && parameterIndex(oldFunction, *parameter) == selection.traceParameter) {
    result.traceParameter = parameterIndex(newFunction, *parameter);
  }
  result.traceStale = result.traceParameter < 0;
}

} // namespace

RefreshSelection restoreRefreshSelection(const Workspace &previous, const Workspace &replacement,
                                         const RefreshSelection &selection) {
  RefreshSelection result;
  if (previous.root != replacement.root) {
    return result;
  }

  if (selection.explorer) {
    if (canRestoreExplorer(previous, replacement, *selection.explorer)) {
      result.explorer = selection.explorer;
    } else {
      result.explorerStale = true;
    }
  }
  restoreTrace(previous, replacement, selection, result);
  return result;
}

} // namespace sq::gui
