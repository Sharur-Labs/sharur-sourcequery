#include "syntax.hpp"

namespace sq {
namespace {
// In a long left-associative chain the same operands occur in many subtrees.
// Bound the preview for each site to avoid storing quadratically many bytes.
std::string expression_preview(std::string_view expression) {
  if (expression.size() <= lifecycle_preview_bytes) {
    return std::string(expression);
  }
  auto end = lifecycle_preview_bytes;
  while (end && (static_cast<unsigned char>(expression[end]) & 0xc0) == 0x80) {
    --end;
  }
  return std::string(expression.substr(0, end)) + "…";
}

std::string_view method_family(std::string_view name) {
  const auto split = name.find('_');
  if (split == std::string_view::npos || split + 1 == name.size()) {
    return {};
  }
  const auto family = name.substr(0, split);
  if (family == "checked" || family == "saturating" || family == "wrapping") {
    return family;
  }
  return {};
}
} // namespace

void rust_ops(SourceFile &file, TSNode root, std::string_view source) {
  using lifecycle_syntax::child;
  using lifecycle_syntax::kind;
  syntax::walk(root, [&](TSNode node, const auto &) {
    // Anchor each row at its own operator or method name, even in chains.
    if (kind(node) == "binary_expression") {
      const auto op = child(node, "operator");
      if (lifecycle_syntax::among(op, {"+", "-", "*"})) {
        fact(file, "rust_arithmetic", op,
             {std::string_view("operator"), kind(op), expression_preview(text(source, node))});
      }
    } else if (kind(node) == "call_expression") {
      auto target = child(node, "function");
      if (kind(target) == "generic_function") {
        target = child(target, "function");
      }
      if (kind(target) == "field_expression") {
        const auto method = child(target, "field");
        const auto name = text(source, method);
        const auto family = method_family(name);
        if (!family.empty()) {
          fact(file, "rust_arithmetic", method,
               {family, name, expression_preview(text(source, node))});
        }
      }
    }
    return true;
  });
}
} // namespace sq
