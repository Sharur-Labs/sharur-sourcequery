#include "reference.hpp"

#include <array>
#include <string>

namespace sq {
namespace {

struct Entry {
  std::string_view name;
  std::string_view languages;
  std::string_view risk;
  std::array<std::string_view, 3> migration;
  std::string_view validation;
  std::string_view docs;
  std::string_view extra_docs;
};

constexpr std::array entries{
    Entry{"strcpy",
          "C / C++",
          "Copies through a NUL without checking destination capacity.",
          {"int n = snprintf(dst, cap, \"%s\", src)",
           "Use actual dst capacity and a non-overlapping NUL-terminated src.",
           "Use the output only when n >= 0 && (size_t)n < cap."},
          "Test zero capacity, exact fit, and oversized input.",
          "https://en.cppreference.com/w/c/string/byte/strcpy",
          "https://en.cppreference.com/w/c/io/fprintf"},
    Entry{"strcat",
          "C / C++",
          "Scans for a NUL and appends without checking capacity.",
          {"Use memchr within actual byte capacities cap (dst) and src_cap (src).",
           "Reject missing NULs. used = dst NUL offset, src_len = src NUL offset.",
           "Require src_len < cap - used. memmove(dst + used, src, src_len + 1)."},
          "Test missing NUL in either buffer, exact fit, and oversized input.",
          "https://en.cppreference.com/w/c/string/byte/strcat",
          "https://en.cppreference.com/w/c/string/byte/memmove"},
    Entry{"sprintf",
          "C / C++",
          "Formats output without knowing the destination capacity.",
          {"Use snprintf with the actual dst capacity and a literal format.",
           "Set n to snprintf's return value.",
           "Use the output only when n >= 0 && (size_t)n < cap."},
          "Test exact fit, truncation, and error handling.",
          "https://en.cppreference.com/w/c/io/fprintf",
          {}},
    Entry{"snprintf",
          "C / C++",
          "A bounded write can still truncate output or report an error.",
          {"Use actual dst capacity and a literal format with matching types.",
           "Set n to snprintf's return value.",
           "Use the output only when n >= 0 && (size_t)n < cap."},
          "Test zero capacity, exact fit, and oversized input.",
          "https://en.cppreference.com/w/c/io/fprintf",
          {}},
    Entry{"gets",
          "C",
          "Reads a line with no way to limit writes to the buffer.",
          {"Use fgets(buf, cap, stdin) and check the return value.",
           "Strip a retained newline if needed. Reject or drain partial lines."},
          "Test EOF, newline retention, and a line longer than the buffer.",
          "https://en.cppreference.com/w/c/io/fgets",
          {}},
    Entry{"std::vector::operator[]",
          "C++",
          "An out-of-range access has undefined behavior.",
          {"Use v.at(i) and handle std::out_of_range.",
           "Use an iterator or range-based loop if no index is needed."},
          "Test an empty vector and indices at and beyond the end.",
          "https://en.cppreference.com/w/cpp/container/vector/at",
          {}},
    Entry{"pickle.loads",
          "Python",
          "Loading untrusted pickles can execute code.",
          {"Use json.loads for data and validate the decoded shape.",
           "Migrate trusted legacy data in a controlled conversion step."},
          "Test expected records, malformed data, and wrong types.",
          "https://docs.python.org/3/library/pickle.html",
          "https://docs.python.org/3/library/json.html"},
    Entry{"yaml.load",
          "Python (PyYAML)",
          "Choosing an unsafe loader can construct arbitrary objects.",
          {"Use yaml.safe_load and validate the decoded shape."},
          "Test valid records and rejection of unsupported tags.",
          "https://pyyaml.org/wiki/PyYAMLDocumentation",
          {}},
    Entry{"eval",
          "Python / JavaScript / TypeScript / TSX",
          "Treats text as code with access to the running process.",
          {"Use JSON.parse or json.loads for data and validate its shape.",
           "Map approved actions to functions explicitly."},
          "Test that malformed data and unknown actions are rejected.",
          "https://tc39.es/ecma262/#sec-json.parse",
          "https://docs.python.org/3/library/json.html"},
    Entry{"innerHTML",
          "DOM",
          "Parses assigned strings as HTML instead of displaying text.",
          {"Set node.textContent = text for plain text.",
           "Sanitize permitted markup when rich HTML is required."},
          "Test that markup-like input stays text in the plain-text path.",
          "https://developer.mozilla.org/en-US/docs/Web/API/Node/textContent",
          {}},
    Entry{"dangerouslySetInnerHTML",
          "React",
          "Bypasses React's usual escaping and inserts an HTML string.",
          {"Render text as React children, for example <div>{text}</div>.",
           "Sanitize permitted markup when rich HTML is required."},
          "Test that markup-like input stays text in the plain-text path.",
          "https://react.dev/reference/react-dom/components/common",
          {}},
    Entry{"child_process.exec",
          "Node.js",
          "Invokes a shell to interpret a command string.",
          {"Use execFile with a trusted executable and an argument array.",
           "Keep shell disabled and validate the arguments."},
          "Use a test executable to check the exact argument boundaries.",
          "https://nodejs.org/api/child_process.html",
          {}},
    Entry{"Vec::set_len",
          "Rust",
          "Can expose uninitialized elements or skip dropping values.",
          {"Use resize_with for initialized growth or truncate to shrink."},
          "Test empty, growing, and shrinking vectors and resulting values.",
          "https://doc.rust-lang.org/std/vec/struct.Vec.html#method.resize_with",
          {}},
    Entry{"std::ptr::copy_nonoverlapping",
          "Rust",
          "Invalid pointers, lengths, or overlap cause undefined behavior.",
          {"Use copy_from_slice for equal-length slices.",
           "Use copy_within for overlaps inside the same slice."},
          "Test empty and equal-length copies and overlap handling.",
          "https://doc.rust-lang.org/std/ptr/fn.copy_nonoverlapping.html",
          {}},
    Entry{"template.HTML",
          "Go",
          "Asserts that a string is trusted HTML and bypasses escaping.",
          {"Pass plain strings to html/template so it escapes them.",
           "Sanitize permitted markup when rich HTML is required."},
          "Test that markup-like input is escaped in text fields.",
          "https://pkg.go.dev/html/template#HTML",
          {}},
};

} // namespace

Result api_reference(std::string_view name) {
  if (name == "dangerousinnerhtml") {
    name = "dangerouslySetInnerHTML";
  }
  Result result;
  result.columns = {"section", "guidance"};
  const auto add = [&](std::string_view section, std::string_view guidance) {
    if (!guidance.empty()) {
      result.rows.push_back({std::string(section), std::string(guidance)});
    }
  };
  for (const auto &entry : entries) {
    if (entry.name != name) {
      continue;
    }
    add("API", std::string(entry.name) + " (" + std::string(entry.languages) + ")");
    add("Risk", entry.risk);
    for (const auto line : entry.migration) {
      add("Migration", line);
    }
    add("Validate", entry.validation);
    add("Docs", entry.docs);
    add("Docs", entry.extra_docs);
    return result;
  }
  add("Coverage", "No reference entry for that exact API name.");
  add("Coverage", "Absence from this reference is not a safety guarantee.");
  return result;
}

} // namespace sq
