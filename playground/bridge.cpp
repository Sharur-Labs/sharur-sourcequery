// The browser supplies an in-memory /project directory and one query at a time.
// Reuse the CLI for discovery, rules, query execution and output formatting.
#include "cli.hpp"

#include <emscripten.h>
#include <iostream>
#include <sstream>

extern "C" EMSCRIPTEN_KEEPALIVE int sq_query(char *statement) {
  char command[] = "sq";
  char root[] = "/project";
  char flag[] = "-q";
  char *args[] = {command, root, flag, statement, nullptr};
  std::istringstream input;
  return sq::run(4, args, input, std::cout, std::cerr);
}
