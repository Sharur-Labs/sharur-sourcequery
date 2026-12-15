#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sq {
// Source lines, UTF-8 byte columns and positions are one-based.
// Offsets are zero-based byte indices, and end offsets are exclusive.
using Names = std::vector<std::string>;

struct CallSite {
  std::size_t offset, end_offset;
};

struct BranchArm {
  std::size_t control_offset, offset, end_offset;
  int line, column;
  std::string_view label; // Static spelling chosen by the syntax extractor.
  std::size_t exhaustive_arms = 0;
};

using BranchPath = std::vector<BranchArm>;

// Empty defaults on the added collections preserve existing partial aggregate
// initializers under -Wmissing-field-initializers.

enum class BindingKind : std::uint8_t {
  positional,
  positional_only,
  keyword,
  keyword_only,
  variadic_positional,
  variadic_keyword,
};

struct Parameter {
  std::string name;
  int position = 0, line = 0, column = 0;
  BindingKind kind = BindingKind::positional;
};
struct Argument {
  std::string text;
  int position = 0, line = 0, column = 0;
  std::size_t offset = 0;
  Names identifiers;
  BindingKind kind = BindingKind::positional;
  // A Python keyword is part of the owned argument text. Store byte offsets so
  // moving the record cannot invalidate the name.
  std::uint32_t keyword_offset = 0, keyword_length = 0;

  [[nodiscard]] std::string_view keyword() const {
    return std::string_view(text).substr(keyword_offset, keyword_length);
  }
};
struct Call {
  std::string callee;
  int line = 0, column = 0;
  std::vector<Argument> arguments;
  bool supported = true; // false for dynamic calls or locally shadowed callees
  std::size_t offset = 0, end_offset = 0;
  BranchPath branches = {}; // NOLINT(readability-redundant-member-init)
};
struct Assignment {
  std::string name;
  Names identifiers;
  std::size_t offset = 0,
              scope_end = 0; // zero scope_end for updates, nonzero for lexical declarations
  int line = 0, column = 0;
  std::optional<CallSite> result_call = std::nullopt;
  BranchPath branches = {}; // NOLINT(readability-redundant-member-init)
};
struct ReturnValue {
  int line, column;
  std::size_t offset;
  Names identifiers;
  std::optional<CallSite> result_call;
  BranchPath branches;
  std::size_t end_offset = 0;
};
struct Function {
  std::string name;
  int line = 0, column = 0, end_line = 0;
  std::vector<Parameter> parameters;
  std::vector<Call> calls;
  std::vector<Assignment> assignments;
  bool eligible = true;                  // false for methods and nested definitions
  bool file_local = false;               // e.g. static in C
  std::string scope;                     // :: separated C++ or Rust scope
  Names exports;                         // JS/TS exported names including default
  std::vector<ReturnValue> returns = {}; // NOLINT(readability-redundant-member-init)
};
struct Import {
  std::string local, module, member; // member empty denotes module binding
};
struct SourceFile {
  std::string path, language;
  std::vector<Function> functions;
  bool has_errors = false;
  std::vector<Import> imports;
  std::string package; // Go package name
};
} // namespace sq
