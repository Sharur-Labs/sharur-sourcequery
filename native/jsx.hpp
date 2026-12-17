#pragma once

#include "extract.hpp"

namespace sq {
struct JsxBinding {
  std::string_view name;
  TSNode expression;
};

std::optional<JsxBinding> jsx_binding(TSNode node, TSNode parent, std::string_view source);
} // namespace sq
