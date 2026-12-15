// The browser supplies an in-memory /project directory and one query at a time.
// Reuse the CLI for discovery, rules, query execution and output formatting.
#include "cli.hpp"
#include "completion.hpp"

#include <emscripten.h>
#include <exception>
#include <iomanip>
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

extern "C" EMSCRIPTEN_KEEPALIVE const char *sq_complete(const char *query, std::size_t cursor) {
  static std::string response;
  try {
    std::ostringstream diagnostics;
    const sq::QueryEngine index(sq::discover("/project", diagnostics));
    const auto result = sq::complete(query, cursor, &index);
    std::ostringstream json;
    json << "{\"begin\":" << result.replace_begin << ",\"end\":" << result.replace_end
         << ",\"incomplete\":" << (result.incomplete ? "true" : "false") << ",\"suggestions\":[";
    const char *separator = "";
    for (const auto &choice : result.suggestions) {
      // Native completions exclude control characters. Quotes and backslashes need escaping.
      json << separator << "{\"replacement\":" << std::quoted(choice.replacement)
           << ",\"display\":" << std::quoted(choice.display) << '}';
      separator = ",";
    }
    response = json.str() + "]}";
    return response.c_str();
  } catch (const std::exception &) {
    return nullptr;
  }
}
