#include "../../native/cli.hpp"

// This isolated experiment needs the private call-level resolver. The public
// argument links omit calls without arguments. This translation unit replaces
// native/flow.o in the experiment binary and leaves the production API alone.
#include "../../native/flow.cpp"

#include <charconv>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace {

constexpr std::string_view usage =
    "Usage: anchor REPOSITORY INDEX-RELATIVE-PATH DEFINITION-LINE BYTE-COLUMN\n"
    "Use the exact indexed definition start. Lines and UTF-8 byte columns start at 1.\n";

struct Definition {
  const sq::SourceFile *source;
  const sq::Function *function;
};

using Definitions = std::unordered_map<const sq::Function *, const sq::SourceFile *>;

struct IncomingSite {
  Definition caller;
  const sq::Call *call;
  sq::Resolution resolution;
};

int coordinate(std::string_view text) {
  int value = 0;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || value < 1) {
    throw std::runtime_error("Definition lines and byte columns must be positive integers.");
  }
  return value;
}

std::optional<Definition> select_definition(const std::vector<sq::SourceFile> &files,
                                            std::string_view path, int line, int column) {
  const auto source =
      std::find_if(files.begin(), files.end(), [&](const auto &item) { return item.path == path; });
  if (source == files.end()) {
    throw std::runtime_error(
        "Path is absent from the index. Use its exact index-relative spelling.");
  }
  std::optional<Definition> result;
  for (const auto &function : source->functions) {
    if (function.line == line && function.column == column) {
      if (result.has_value()) {
        throw std::runtime_error("More than one indexed definition starts at these coordinates.");
      }
      result = Definition{&*source, &function};
    }
  }
  return result;
}

std::string cell(std::string_view text) {
  return sq::detail::display_text(text, std::numeric_limits<std::size_t>::max());
}

void print_definition(const Definition &definition) {
  const auto &file = *definition.source;
  const auto &function = *definition.function;
  std::cout << "definition\t" << cell(file.path) << '\t' << function.line << '\t' << function.column
            << '\t' << cell(function.name) << '\t' << cell(file.language) << '\t'
            << (function.eligible ? "eligible-target" : "unsupported-target") << '\t'
            << (file.has_errors ? "parse-errors" : "parsed") << '\n';
}

void print_call(std::string_view direction, const Definition &caller, const sq::Call &call,
                const sq::Resolution &resolution, const Definitions &definitions) {
  std::cout << direction << '\t' << cell(caller.source->path) << '\t' << caller.function->line
            << '\t' << caller.function->column << '\t' << cell(caller.function->name) << '\t'
            << call.line << '\t' << call.column << '\t' << cell(call.callee) << '\t'
            << call.arguments.size() << '\t' << resolution.status;
  if (const auto *target = resolution.function) {
    std::cout << '\t' << cell(definitions.at(target)->path) << '\t' << target->line << '\t'
              << target->column << '\t' << cell(target->name);
  } else {
    std::cout << "\t-\t-\t-\t-";
  }
  std::cout << '\n';
}

void report(const std::vector<sq::SourceFile> &files, const Definition &anchor) {
  const sq::Resolver resolver(files);
  Definitions definitions;
  for (const auto &file : files) {
    for (const auto &function : file.functions) {
      definitions.emplace(&function, &file);
    }
  }

  print_definition(anchor);
  std::cout << "direction\tcaller_path\tcaller_line\tcaller_column\tcaller\t"
               "call_line\tcall_column\twritten_callee\targuments\tstatus\t"
               "target_path\ttarget_line\ttarget_column\ttarget\n";
  std::map<std::string_view, std::size_t> statuses{
      {"ambiguous", 0}, {"resolved", 0}, {"unresolved", 0}, {"unsupported", 0}};
  std::vector<IncomingSite> incoming;
  std::size_t indexed_calls = 0;
  for (const auto &file : files) {
    for (const auto &function : file.functions) {
      const Definition caller{&file, &function};
      for (const auto &call : function.calls) {
        const auto resolution = resolver.resolve(file, function, call);
        ++statuses[resolution.status];
        ++indexed_calls;
        if (&function == anchor.function) {
          print_call("outgoing", caller, call, resolution, definitions);
        }
        if (resolution.function == anchor.function) {
          incoming.push_back({caller, &call, resolution});
        }
      }
    }
  }
  for (const auto &site : incoming) {
    print_call("incoming", site.caller, *site.call, site.resolution, definitions);
  }
  std::cout << "coverage\tindexed_files\t" << files.size() << '\n'
            << "coverage\tindexed_calls\t" << indexed_calls << '\n'
            << "coverage\toutgoing_sites\t" << anchor.function->calls.size() << '\n'
            << "coverage\tincoming_resolved_sites\t" << incoming.size() << '\n';
  for (const auto &[status, count] : statuses) {
    std::cout << "coverage\t" << status << '\t' << count << '\n';
  }
  std::size_t partial = 0;
  for (const auto &file : files) {
    if (file.has_errors) {
      ++partial;
      std::cout << "partial_file\t" << cell(file.path) << '\n';
    }
  }
  std::cout
      << "coverage\tfiles_with_parse_errors\t" << partial << '\n'
      << "note\tIncoming rows include only syntactically resolved sites for this definition.\n"
      << "note\tAmbiguous, unsupported, unresolved and unindexed sites may contain other "
         "callers.\n";
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--help") {
    std::cout << usage;
    return 0;
  }
  if (argc != 5) {
    std::cerr << usage;
    return 2;
  }
  try {
    const std::string_view path = argv[2];
    if (path.empty() || std::filesystem::path(path).is_absolute()) {
      throw std::runtime_error("Use an index-relative source path.");
    }
    const auto line = coordinate(argv[3]);
    const auto column = coordinate(argv[4]);
    const auto files = sq::discover(argv[1], std::cerr);
    const auto anchor = select_definition(files, path, line, column);
    if (!anchor) {
      throw std::runtime_error("No indexed definition starts at those coordinates.");
    }
    report(files, *anchor);
    return 0;
  } catch (const std::exception &error) {
    sq::detail::diagnostic(std::cerr, "error", error.what());
    return 1;
  }
}
