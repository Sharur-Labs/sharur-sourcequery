#include "syntax.hpp"

#include <unordered_map>
#include <unordered_set>

namespace sq {
namespace {
using namespace lifecycle_syntax;
using Nodes = std::vector<TSNode>;

TSNode expression(TSNode node) {
  for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
    const auto part = ts_node_named_child(node, i);
    if (kind(part) != "comment") {
      return part;
    }
  }
  return {};
}

TSNode spawn_body(TSNode statement) {
  const auto call = expression(statement);
  if (kind(call) != "call_expression") {
    return {};
  }
  auto callee = child(call, "function");
  while (kind(callee) == "parenthesized_expression") {
    callee = expression(callee);
  }
  return kind(callee) == "func_literal" ? child(callee, "body") : TSNode{};
}

struct Spawn {
  TSNode statement;
  ByteOffset start, end;
  std::string captures = {};
  std::unordered_set<std::string_view> seen = {};
};

struct Binding {
  ByteOffset start, end;
  bool variable;
};

bool declares(TSNode list, TSNode statement) {
  if (kind(statement) == "type_switch_statement") {
    return ts_node_eq(list, child(statement, "alias"));
  }
  if (!among(statement, {"short_var_declaration", "range_clause", "receive_statement"}) ||
      !ts_node_eq(list, child(statement, "left"))) {
    return false;
  }
  auto op = ts_node_next_sibling(list);
  while (kind(op) == "comment") {
    op = ts_node_next_sibling(op);
  }
  return kind(op) == ":=";
}

// A binding starts *after* its initializer. For x := x + 1 in a closure,
// the right-hand x may still name a variable from the enclosing function.
std::optional<Binding> declaration(const Nodes &path) {
  const auto parent = syntax::parent(path);
  if (among(parent, {"parameter_declaration", "variadic_parameter_declaration"})) {
    if (path.size() >= 3) {
      const auto body = child(path[path.size() - 3], "body");
      if (kind(body) == "block") {
        return Binding{ts_node_start_byte(body), ts_node_end_byte(body), true};
      }
    }
    return Binding{};
  }
  auto statement = parent;
  if (kind(parent) == "expression_list" && path.size() >= 2 &&
      declares(parent, path[path.size() - 2])) {
    statement = path[path.size() - 2];
    if (kind(statement) == "type_switch_statement") {
      const auto value = child(statement, "value");
      if (ts_node_is_null(value)) {
        return Binding{};
      }
      return Binding{ts_node_end_byte(value), ts_node_end_byte(statement), true};
    }
  } else if (!among(parent, {"var_spec", "const_spec"})) {
    return std::nullopt;
  }
  for (auto it = path.rbegin(); it != path.rend(); ++it) {
    if (among(*it, {"block", "if_statement", "for_statement", "expression_switch_statement",
                    "type_switch_statement", "expression_case", "default_case", "type_case",
                    "communication_case"})) {
      return Binding{ts_node_end_byte(statement), ts_node_end_byte(*it),
                     kind(statement) != "const_spec"};
    }
  }
  return Binding{}; // Package declarations are not captures.
}

bool field_key(const Nodes &path) {
  const auto depth = path.size();
  if (depth < 4 || kind(path.back()) != "literal_element" ||
      kind(path[depth - 2]) != "keyed_element" ||
      !ts_node_eq(path.back(), child(path[depth - 2], "key"))) {
    return false;
  }
  // Follow the Go parameter-use convention for ambiguous named literal types.
  return !among(child(path[depth - 4], "type"), {"map_type", "array_type", "slice_type"});
}

class Closures {
public:
  void spawn(TSNode statement) {
    const auto body = spawn_body(statement);
    if (!ts_node_is_null(body)) {
      prune(ts_node_start_byte(statement));
      active_.push_back(sites.size());
      sites.push_back({statement, ts_node_start_byte(body), ts_node_end_byte(body)});
    }
  }

  void identifier(std::string_view name, ByteOffset offset, const Nodes &path) {
    if (name == "_") {
      return;
    }
    if (const auto binding = declaration(path)) {
      if (binding->end != 0) {
        locals_[name].push_back(*binding);
      }
      return;
    }
    prune(offset);
    if (active_.empty() || field_key(path)) {
      return;
    }
    const auto found = locals_.find(name);
    if (found == locals_.end()) {
      return;
    }
    auto &bindings = found->second;
    while (!bindings.empty() && offset >= bindings.back().end) {
      bindings.pop_back();
    }
    const auto binding = std::find_if(bindings.rbegin(), bindings.rend(), [&](const Binding &b) {
      return b.start <= offset && offset < b.end;
    });
    if (binding == bindings.rend() || !binding->variable) {
      return;
    }
    for (const auto index : active_) {
      auto &site = sites[index];
      if (binding->start < site.start && site.start <= offset && offset < site.end &&
          site.seen.insert(name).second) {
        if (!site.captures.empty()) {
          site.captures += ',';
        }
        site.captures += name;
      }
    }
  }

  std::vector<Spawn> sites;

private:
  void prune(ByteOffset offset) {
    while (!active_.empty() && offset >= sites[active_.back()].end) {
      active_.pop_back();
    }
  }

  std::vector<std::size_t> active_;
  std::unordered_map<std::string_view, std::vector<Binding>> locals_;
};
} // namespace

void go_slices(SourceFile &file, TSNode root, std::string_view source) {
  Closures closures;
  const bool may_spawn = source.find("go") != std::string_view::npos;
  syntax::walk(root, [&](TSNode node, const Nodes &path) {
    const auto type = kind(node);
    if (type == "slice_expression") {
      const auto bound = [&](std::string_view field) -> FactValue {
        const auto value = child(node, field);
        if (ts_node_is_null(value)) {
          return nullptr;
        }
        return text(source, value);
      };
      fact(file, "go_slices", node,
           {bound("operand"), bound("start"), bound("end"), bound("capacity"),
            static_cast<int>(!ts_node_is_null(child(node, "capacity")))});
    } else if (type == "go_statement") {
      closures.spawn(node);
    } else if (may_spawn && type == "identifier") {
      closures.identifier(text(source, node), ts_node_start_byte(node), path);
    }
    return true;
  });
  for (const auto &site : closures.sites) {
    fact(file, "go_spawns", site.statement, {site.captures});
  }
}
} // namespace sq
