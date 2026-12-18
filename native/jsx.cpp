#include "jsx.hpp"
#include "syntax.hpp"

namespace sq {
namespace {
// Comments can occur on either side of the equals sign and inside braces.
TSNode operand(TSNode node, unsigned index = 0) {
  for (uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
    const auto item = ts_node_named_child(node, i);
    if (!ts_node_is_extra(item) && index-- == 0) {
      return item;
    }
  }
  return {};
}
} // namespace

std::optional<JsxBinding> jsx_binding(TSNode node, TSNode parent, std::string_view source) {
  using namespace lifecycle_syntax;
  // A JSX expression in the children of an element is never a spread attribute.
  if (!among(parent, {"jsx_opening_element", "jsx_self_closing_element"}) ||
      ts_node_has_error(node)) {
    return std::nullopt;
  }
  if (kind(node) == "jsx_expression") {
    const auto spread = operand(node);
    if (kind(spread) == "spread_element") {
      const auto expression = operand(spread);
      if (!ts_node_is_null(expression)) {
        return JsxBinding{"...", expression};
      }
    }
  } else if (kind(node) == "jsx_attribute") {
    const auto key = operand(node);
    if (kind(key) != "property_identifier") {
      return std::nullopt;
    }
    const auto name = text(source, key);
    if (name == "dangerouslySetInnerHTML" || name == "href" || name == "src" || name == "action") {
      auto expression = operand(node, 1);
      if (kind(expression) == "jsx_expression") {
        expression = operand(expression);
      }
      if (!ts_node_is_null(expression)) {
        return JsxBinding{name, expression};
      }
    }
  }
  return std::nullopt;
}

} // namespace sq
