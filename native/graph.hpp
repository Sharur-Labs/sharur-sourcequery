#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sq {
// IDs are 1-based vector positions within a single immutable index snapshot.
// A zero target marks a call for which static analysis found no unique target.
struct GraphFile {
  std::string path, language;
  bool has_errors = false;
  std::size_t functions = 0, calls = 0;
};
struct GraphFunction {
  std::uint32_t file = 0;
  std::string name;
  int line = 0, column = 0;
};
struct GraphCall {
  std::uint32_t from = 0, to = 0;
  std::string callee, status;
  int line = 0, column = 0;
};
struct CodeGraph {
  std::vector<GraphFile> files;
  std::vector<GraphFunction> functions;
  std::vector<GraphCall> calls;
};
} // namespace sq
