#include "syntax.hpp"

namespace sq {
namespace {
using lifecycle_syntax::among;
using lifecycle_syntax::child;
using lifecycle_syntax::kind;

std::string owner_name(std::string_view source, const std::vector<TSNode> &ancestors) {
  std::string owner;
  bool in_class = false;
  for (auto node : ancestors) {
    if (!among(node, {"class", "module"})) {
      continue;
    }
    in_class = kind(node) == "class";
    auto name = text(source, child(node, "name"));
    if (name.substr(0, 2) == "::") {
      owner.clear();
      name.remove_prefix(2);
    } else if (!owner.empty()) {
      owner += "::";
    }
    owner += name;
  }
  return in_class ? owner : std::string{};
}

// Keep the source spelling of static names. Never evaluate interpolations.
std::optional<std::string_view> literal_name(std::string_view source, TSNode node) {
  if (kind(node) == "simple_symbol") {
    return text(source, node).substr(1);
  }
  if (kind(node) == "hash_key_symbol") {
    return text(source, node);
  }
  if (!among(node, {"string", "delimited_symbol", "bare_symbol", "bare_string"})) {
    return std::nullopt;
  }
  if (ts_node_named_child_count(node) == 0) {
    return std::string_view{""};
  }
  const auto content = ts_node_named_child(node, 0);
  if (ts_node_named_child_count(node) == 1 && kind(content) == "string_content") {
    return text(source, content);
  }
  return std::nullopt;
}

void append_action(std::string &json, std::string_view name) {
  constexpr std::string_view hex = "0123456789abcdef";
  if (json.size() > 1) {
    json += ',';
  }
  json += '"';
  for (const unsigned char byte : name) {
    if (byte < 0x20) {
      json += "\\u00";
      json += hex[byte >> 4];
      json += hex[byte & 15];
    } else {
      if (byte == '"' || byte == '\\') {
        json += '\\';
      }
      json += static_cast<char>(byte);
    }
  }
  json += '"';
}

// A dynamic filter must not look like an explicit empty or partial list.
std::optional<std::string> actions(std::string_view source, TSNode value) {
  std::string json = "[";
  if (among(value, {"array", "symbol_array", "string_array"})) {
    for (uint32_t i = 0; i < ts_node_named_child_count(value); ++i) {
      const auto item = ts_node_named_child(value, i);
      if (kind(item) == "comment") {
        continue;
      }
      const auto name = literal_name(source, item);
      if (!name) {
        return std::nullopt;
      }
      append_action(json, *name);
    }
  } else if (const auto name = literal_name(source, value)) {
    append_action(json, *name);
  } else {
    return std::nullopt;
  }
  json += ']';
  return json;
}
} // namespace

void ruby_macros(SourceFile &file, TSNode root, std::string_view source) {
  syntax::walk(root, [&](TSNode node, const auto &ancestors) {
    if (among(node, {"method", "singleton_method", "singleton_class", "lambda"})) {
      return false;
    }
    if (kind(node) != "call") {
      return true;
    }
    const auto receiver = child(node, "receiver");
    if (!ts_node_is_null(receiver) && kind(receiver) != "self") {
      return true;
    }
    const auto method = child(node, "method");
    if (ts_node_is_null(method)) {
      return true;
    }
    const auto macro = text(source, method);
    if (macro != "before_action" && macro != "skip_before_action" && macro != "around_action") {
      return true;
    }
    const auto owner = owner_name(source, ancestors);
    if (owner.empty()) {
      return true;
    }

    std::optional<std::string> only, except;
    const auto read_option = [&](TSNode pair) {
      const auto key = literal_name(source, child(pair, "key"));
      if (key == "only") {
        only = actions(source, child(pair, "value"));
      } else if (key == "except") {
        except = actions(source, child(pair, "value"));
      }
    };
    std::vector<FactValue> callbacks;
    const auto args = child(node, "arguments");
    if (!ts_node_is_null(args)) {
      for (uint32_t i = 0; i < ts_node_named_child_count(args); ++i) {
        const auto arg = ts_node_named_child(args, i);
        if (kind(arg) == "pair") {
          read_option(arg);
        } else if (kind(arg) == "hash") {
          for (uint32_t j = 0; j < ts_node_named_child_count(arg); ++j) {
            read_option(ts_node_named_child(arg, j));
          }
        } else if (kind(arg) != "comment") {
          callbacks.emplace_back(literal_name(source, arg).value_or(text(source, arg)));
        }
      }
    }
    if (callbacks.empty()) {
      callbacks.emplace_back(nullptr);
    }
    for (const auto &callback : callbacks) {
      fact(file, "controller_macros", node,
           {FactValue(owner), macro, callback,
            only ? FactValue(*only) : FactValue(nullptr),
            except ? FactValue(*except) : FactValue(nullptr)}, nullptr);
    }
    return false;
  });
}
} // namespace sq
