#pragma once

#include "identifiers.hpp"
#include "varint.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sq {
// Source lines, UTF-8 byte columns and positions are one-based.
// Offsets are zero-based byte indices, and end offsets are exclusive.
using Names = std::vector<std::string>;
// Tree-sitter reports byte positions as unsigned 32-bit offsets.
using ByteOffset = std::uint32_t;

enum class Builtin : std::uint8_t {
  none, trace, lifecycle, locate, calls_to, calls_from, definitions, arithmetic
};

struct CallSite {
  ByteOffset offset, end_offset;
};

struct BranchArm {
  ByteOffset control_offset, offset, end_offset;
  int line, column;
  std::uint32_t exhaustive_arms = 0;
  std::string_view label; // Static spelling chosen by the syntax extractor.
};

using BranchPath = std::vector<BranchArm>;

enum class BindingKind : std::uint8_t {
  positional,
  positional_only,
  keyword,
  keyword_only,
  variadic_positional,
  variadic_keyword,
  unsupported,
};

inline constexpr std::size_t lifecycle_preview_bytes = 160;

// Explicit defaults on trailing fields keep partial aggregate initializers
// warning-free under -Wmissing-field-initializers.
struct Parameter {
  std::string name;
  int position = 0, line = 0, column = 0;
  BindingKind kind = BindingKind::positional;
  std::string preprocessor = {}; // NOLINT(readability-redundant-member-init)
};
struct Argument {
  std::string text;
  int position = 0, line = 0, column = 0;
  ByteOffset offset = 0;
  Identifiers identifiers;
  BindingKind kind = BindingKind::positional;
  // A named argument keyword is part of the owned argument text. Store byte offsets so
  // moving the record cannot invalidate the name.
  ByteOffset keyword_offset = 0, keyword_length = 0;
  // Nonzero when this record keeps only the prefix needed by lifecycle previews
  // and named-argument binding. The source snapshot or SQL holds the full text.
  ByteOffset original_text_length = 0;
  std::string keyword_key = {}; // NOLINT(readability-redundant-member-init)
  std::string splat = {}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] inline std::string_view argument_keyword(const Argument &argument) {
  return std::string_view(argument.text).substr(argument.keyword_offset, argument.keyword_length);
}

struct Call {
  std::string callee;
  int line = 0, column = 0;
  std::vector<Argument> arguments;
  bool supported = true; // false for dynamic calls or locally shadowed callees
  ByteOffset offset = 0, end_offset = 0;
  BranchPath branches = {}; // NOLINT(readability-redundant-member-init)
  std::uint32_t receiver = 0; // one-based index in SourceFile::receiver_types, zero if unknown
  std::uint32_t cpp_name = 0; // optional one-based canonical name, preserves callee for display
  // A factory result refers to one exact initializer in this function.
  std::optional<CallSite> cpp_receiver_initializer = std::nullopt;
  std::uint32_t cpp_field_receiver = 0; // one-based in SourceFile::cpp_field_receivers
  bool cpp_receiver_pointer = false;
  std::string preprocessor = {}; // NOLINT(readability-redundant-member-init)
  bool in_unsafe = false;
  bool boundary_sink = false;
  // NOLINTBEGIN(readability-redundant-member-init)
  std::string import_path = {};
  std::string string_comparison = {};
  std::string dispatch_kind = {};
  std::string dispatch_target = {};
  // NOLINTEND(readability-redundant-member-init)
};
struct Assignment {
  std::string name;
  Identifiers identifiers;
  ByteOffset offset = 0,
             scope_end = 0; // zero scope_end for updates, nonzero for lexical declarations
  int line = 0, column = 0;
  std::optional<CallSite> result_call = std::nullopt;
  BranchPath branches = {}; // NOLINT(readability-redundant-member-init)
  std::string preprocessor = {}; // NOLINT(readability-redundant-member-init)
};
struct ReturnValue {
  int line, column;
  ByteOffset offset;
  Identifiers identifiers;
  std::optional<CallSite> result_call;
  BranchPath branches;
  ByteOffset end_offset = 0;
  std::string preprocessor = {}; // NOLINT(readability-redundant-member-init)
};
// Each alias step refers to an assignment in its own function. A one-based
// parent index shares the prefix across uses without copying path strings.
struct ParameterAlias {
  std::uint32_t assignment, previous;
};
struct ParameterUse {
  std::uint32_t parameter; // zero-based index within the enclosing function
  int line, column;
  // One-based indices within the function. Zero means no argument or alias.
  std::uint32_t argument, alias;
};

// These facts are appended during extraction, then read sequentially once to
// populate the SQL index. Small values take one byte each.
class ParameterUses {
public:
  void push_back(const ParameterUse &use) {
    std::array<char, field_count * detail::max_varint_bytes> record{};
    auto *end = detail::encode_varint(record.data(), use.parameter);
    end = detail::encode_varint(end, static_cast<std::uint32_t>(use.line));
    end = detail::encode_varint(end, static_cast<std::uint32_t>(use.column));
    end = detail::encode_varint(end, use.argument);
    end = detail::encode_varint(end, use.alias);
    bytes_.insert(bytes_.end(), record.data(), end);
  }

  [[nodiscard]] std::size_t size() const {
    // Only the small-index backend check needs a count. Each field has one
    // terminating byte, so counting those avoids a counter per function.
    const auto fields = std::count_if(bytes_.begin(), bytes_.end(), [](char byte) {
      return static_cast<unsigned char>(byte) < detail::varint_continuation;
    });
    return static_cast<std::size_t>(fields) / field_count;
  }

  void shrink_to_fit() { bytes_.shrink_to_fit(); }

  template <typename Visitor> void for_each(Visitor visit) const {
    const auto *cursor = bytes_.data();
    const auto *end = cursor + bytes_.size();
    while (cursor != end) {
      visit(ParameterUse{detail::decode_varint(cursor), decode_position(cursor),
                         decode_position(cursor), detail::decode_varint(cursor),
                         detail::decode_varint(cursor)});
    }
  }

private:
  static constexpr std::size_t field_count = 5;

  static int decode_position(const char *&cursor) {
    static_assert(std::numeric_limits<int>::digits <= 31);
    const auto value = detail::decode_varint(cursor);
    if (value <= static_cast<std::uint32_t>(std::numeric_limits<int>::max())) {
      return static_cast<int>(value);
    }
    return -1 - static_cast<int>(std::numeric_limits<std::uint32_t>::max() - value);
  }

  std::vector<char> bytes_;
};

struct CppReturnType {
  std::uint32_t owner = 0; // one-based in the declaring file's receiver_types
  std::string scope;
  bool pointer = false;
};

struct Function {
  std::string name;
  int line = 0, column = 0, end_line = 0;
  std::vector<Parameter> parameters;
  std::vector<Call> calls;
  std::vector<Assignment> assignments;
  bool eligible = true;                  // false for definitions without a static target
  bool file_local = false;               // e.g. static in C
  bool static_member = false;            // statically dispatched type member
  std::string scope;                     // lexical scope or Ruby method owner
  Names exports;                         // JS/TS exported names including default
  std::vector<ReturnValue> returns = {}; // NOLINT(readability-redundant-member-init)
  ParameterUses parameter_uses = {}; // NOLINT(readability-redundant-member-init)
  std::vector<ParameterAlias> parameter_use_aliases = {}; // NOLINT(readability-redundant-member-init)
  bool cpp_template = false; // function template definition
  bool member = false; // method with lexical class evidence
  CppReturnType cpp_return_type = {}; // NOLINT(readability-redundant-member-init)
  std::string preprocessor = {}; // NOLINT(readability-redundant-member-init)
  bool in_unsafe = false;
  std::string return_kind = {}; // NOLINT(readability-redundant-member-init)
  // Only used while linking syntax rows. The cache stores the resulting owner IDs.
  ByteOffset syntax_end = 0;
  std::uint32_t syntax_parent = 0;
};
struct Import {
  std::string local, module, member; // member empty denotes module binding
};
struct CppBase {
  std::string owner, base;
  bool final_class = false;
};
struct CppField {
  std::string owner, name, type;
  bool pointer = false, file_local = false;
};
struct CppFieldStep {
  std::string name;
  bool pointer = false;
};
struct CppFieldReceiver {
  std::string type;
  std::vector<CppFieldStep> fields;
  bool pointer = false;
};
struct SyntaxFact {
  std::string table;
  std::uint32_t owner; // one-based index in functions, zero for file scope
  int line, column;
  std::vector<std::optional<std::string>> fields;
};
struct SourceFile {
  std::string path, language;
  std::vector<Function> functions;
  bool has_errors = false;
  std::vector<Import> imports;
  std::string package; // Go or Java package name
  // For cropped arguments, use their offsets and original lengths to read the
  // full expression until it has been inserted into SQL.
  std::shared_ptr<const std::string> argument_source = nullptr;
  // Explicit defaults keep partial aggregate initializers warning-free.
  // NOLINTBEGIN(readability-redundant-member-init)
  // Interned C++ receiver types or lexical script member names, by language.
  Names receiver_types = {};
  Names python_bases = {}; // direct base expressions for imported subclass checks
  Names cpp_call_names = {};
  Names cpp_classes = {};
  Names cpp_local_classes = {};
  std::vector<CppBase> cpp_bases = {};
  // Qualified declarations preserve member hiding and staticness across files.
  Names cpp_declared_members = {};
  Names cpp_static_members = {};
  Names cpp_blocked_members = {};
  // Free prototypes and class using-declarations use qualified names.
  // A trailing :: marks a scope with an inline namespace or using-directive.
  Names cpp_return_blocked_factories = {};
  std::vector<CppField> cpp_fields = {};
  std::vector<CppFieldReceiver> cpp_field_receivers = {};
  std::vector<SyntaxFact> facts = {};
  // NOLINTEND(readability-redundant-member-init)
};
} // namespace sq
