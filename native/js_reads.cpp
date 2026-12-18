#include "js_reads.hpp"
#include "syntax.hpp"

namespace sq {
namespace {
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

bool is_target(TSNode node, TSNode parent, std::string_view source) {
  const auto type = kind(parent);
  if (type == "assignment_expression" || type == "for_in_statement") {
    return ts_node_eq(node, child(parent, "left"));
  }
  if (type == "call_expression" || type == "new_expression") {
    return ts_node_eq(node, child(parent, "function")) ||
           ts_node_eq(node, child(parent, "constructor"));
  }
  return type == "unary_expression" && text(source, child(parent, "operator")) == "delete";
}

std::string message_listener(TSNode node, std::string_view source) {
  const auto target = child(node, "function");
  std::string name;
  if (kind(target) == "identifier" && text(source, target) == "addEventListener") {
    name = "addEventListener";
  } else if (kind(target) == "member_expression" &&
             text(source, child(target, "property")) == "addEventListener") {
    const auto receiver = text(source, child(target, "object"));
    if (receiver == "window" || receiver == "globalThis" || receiver == "self") {
      name = std::string(receiver) + ".addEventListener";
    }
  }
  const auto arguments = child(node, "arguments");
  if (name.empty() || kind(arguments) != "arguments") {
    return {};
  }
  syntax::Cursor cursor(arguments);
  for (bool valid = cursor.first_child(); valid; valid = cursor.next_sibling()) {
    const auto argument = cursor.node();
    if (ts_node_is_named(argument) && !ts_node_is_extra(argument)) {
      const auto value = text(source, argument);
      if (value == "'message'" || value == "\"message\"" || value == "`message`") {
        return name;
      }
      break;
    }
  }
  return {};
}
} // namespace

std::string js_reference(TSNode node, const std::vector<TSNode> &ancestors,
                         std::string_view source) {
  if (kind(node) == "call_expression") {
    return message_listener(node, source);
  }
  if (kind(node) != "member_expression" || ts_node_has_error(node)) {
    return {};
  }

  auto parent = ancestors.rbegin();
  auto value = node;
  while (parent != ancestors.rend() && kind(*parent) == "parenthesized_expression") {
    value = *parent++;
  }
  if (parent != ancestors.rend() && is_target(value, *parent, source)) {
    return {};
  }

  // Only index the outermost request access (req.query.title), but retain
  // the receiver of a method call such as req.query.title.trim().
  const bool inner = parent != ancestors.rend() && kind(*parent) == "member_expression" &&
                     (parent + 1 == ancestors.rend() || !is_target(*parent, parent[1], source));
  std::vector<std::string_view> parts;
  auto object = node;
  while (kind(object) == "member_expression") {
    // Browser roots below are at most three levels deep. Avoid repeatedly
    // walking the entire prefix of a long member chain.
    if (inner && parts.size() >= 3) {
      return {};
    }
    const auto property = child(object, "property");
    if (kind(property) != "property_identifier" || ts_node_is_missing(property)) {
      return {};
    }
    parts.push_back(text(source, property));
    object = child(object, "object");
  }
  if (kind(object) != "identifier") {
    return {};
  }
  const auto root = text(source, object);
  const bool window = root == "window" || root == "globalThis" || root == "self";
  const auto first = parts.back();
  const bool browser = (root == "location" && parts.size() == 1) ||
                       (root == "document" && first == "referrer" && parts.size() == 1) ||
                       (root == "document" && first == "location" && parts.size() == 2) ||
                       (window && first == "name" && parts.size() == 1) ||
                       (window && first == "location" && parts.size() == 2) ||
                       (window && first == "document" && parts.size() == 2 &&
                        parts.front() == "referrer");
  const bool request = !inner && (root == "req" || root == "request" ||
                                  (root == "ctx" && first == "request" && parts.size() > 1));
  if (!browser && !request) {
    return {};
  }
  std::string name(root);
  for (auto part = parts.rbegin(); part != parts.rend(); ++part) {
    name += '.';
    name += *part;
  }
  return name;
}
} // namespace sq
