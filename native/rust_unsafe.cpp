#include "syntax.hpp"

namespace sq {
namespace {
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

// Inspect only the outer modifiers. A parameter's extern function type
// does not give the enclosing function a foreign ABI.
bool unsafe_context(TSNode node, std::string_view source) {
  for (uint32_t i = 0; i < ts_node_child_count(node); ++i) {
    auto part = ts_node_child(node, i);
    if (kind(part) == "function_modifiers" && unsafe_context(part, source)) {
      return true;
    }
    if (kind(part) == "unsafe" && kind(node) == "function_modifiers") {
      return true;
    }
    if (kind(part) == "extern_modifier") {
      for (uint32_t j = 0; j < ts_node_named_child_count(part); ++j) {
        auto abi = ts_node_named_child(part, j);
        if (kind(abi) == "string_literal" && text(source, abi) == "\"C\"") {
          return true;
        }
      }
    }
  }
  return false;
}

// These are spelling-based navigation labels, independent of whether a
// receiver or imported function resolves to a particular standard library type.
bool boundary(TSNode target, std::string_view source) {
  while (kind(target) == "generic_function" || kind(target) == "parenthesized_expression") {
    target = kind(target) == "generic_function" ? child(target, "function")
                                                 : ts_node_named_child(target, 0);
  }
  const bool method = kind(target) == "field_expression";
  const bool scoped = kind(target) == "scoped_identifier";
  const auto leaf = method ? child(target, "field") : scoped ? child(target, "name") : target;
  if (!lifecycle_syntax::among(leaf, {"identifier", "field_identifier"})) {
    return false;
  }
  auto name = text(source, leaf);
  if (name == "add") {
    auto owner = child(target, "path");
    if (kind(owner) == "scoped_identifier") {
      owner = child(owner, "name");
    }
    return method || (scoped && !ts_node_is_null(owner) && text(source, owner) == "ptr");
  }
  return name == "transmute" || name == "assume_init" || name == "offset" ||
         name == "from_raw_parts";
}
} // namespace

void rust_unsafe(SourceFile &file, TSNode root, std::string_view source) {
  // Compiled extraction records functions and their calls in preorder. Keep
  // the parent's call cursor suspended while visiting a nested function.
  struct Owner {
    Function *function;
    ByteOffset end;
    std::size_t next_call;
  };
  std::vector<Owner> owners;
  auto next = file.functions.begin();
  ByteOffset unsafe_end = 0;
  syntax::walk(root, [&](TSNode node, const auto &) {
    const auto start = ts_node_start_byte(node);
    while (!owners.empty() && start >= owners.back().end) {
      owners.pop_back();
    }
    const auto type = kind(node);
    const bool function = type == "function_item" || type == "function_signature_item" ||
                          type == "closure_expression";
    if (type == "unsafe_block" ||
        ((function || type == "foreign_mod_item") && unsafe_context(node, source))) {
      unsafe_end = std::max(unsafe_end, ts_node_end_byte(node));
    }
    const bool active = start < unsafe_end;
    const bool initializer = type == "const_item" || type == "static_item";
    if ((function || initializer) && next != file.functions.end()) {
      const auto point = ts_node_start_point(node);
      if (next->line == static_cast<int>(point.row) + 1 &&
          next->column == static_cast<int>(point.column) + 1) {
        next->in_unsafe = active;
        owners.push_back({&*next++, ts_node_end_byte(node), 0});
      }
    } else if (type == "block") {
      fact(file, "rust_blocks", node, {static_cast<int>(active)},
           owners.empty() ? nullptr : owners.back().function);
    } else if (type == "call_expression" && !owners.empty()) {
      auto &owner = owners.back();
      auto &calls = owner.function->calls;
      if (owner.next_call < calls.size()) {
        auto &call = calls[owner.next_call];
        if (call.offset == start && call.end_offset == ts_node_end_byte(node)) {
          call.in_unsafe = active;
          call.boundary_sink = boundary(child(node, "function"), source);
          ++owner.next_call;
        }
      }
    }
    return type != "macro_invocation";
  });
}
} // namespace sq
