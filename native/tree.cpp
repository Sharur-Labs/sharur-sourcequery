#include "tree.hpp"

#include "cli.hpp"
#include "sql.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <ostream>
#include <unordered_map>

namespace sq {
namespace {
using Row = std::vector<Value>;
using Id = std::int64_t;

class Fields {
public:
  explicit Fields(const Names &columns) {
    for (std::size_t index = 0; index < columns.size(); ++index) {
      columns_.emplace(columns[index], index);
    }
  }

  std::string_view text(const Row &row, std::string_view name) const {
    const auto *value = std::get_if<std::string>(find(row, name));
    return value == nullptr ? std::string_view{} : std::string_view(*value);
  }

  std::int64_t number(const Row &row, std::string_view name) const {
    const auto *value = std::get_if<std::int64_t>(find(row, name));
    return value == nullptr ? 0 : *value;
  }

  bool contains(std::string_view name) const { return columns_.count(name) != 0; }

private:
  const Value *find(const Row &row, std::string_view name) const {
    const auto position = columns_.find(name);
    return position == columns_.end() || position->second >= row.size() ? nullptr
                                                                        : &row[position->second];
  }

  std::unordered_map<std::string_view, std::size_t> columns_;
};

std::vector<Id> read_path(std::string_view path) {
  std::vector<Id> parts;
  while (!path.empty()) {
    const auto slash = path.find('/');
    const auto segment = path.substr(0, slash);
    const auto *end = segment.data() + segment.size();
    Id id = 0;
    const auto parsed = std::from_chars(segment.data(), end, id);
    if (parsed.ec != std::errc{} || parsed.ptr != end || id <= 0) {
      return {};
    }
    parts.push_back(id);
    if (slash == std::string_view::npos) {
      return parts;
    }
    path.remove_prefix(slash + 1);
  }
  return {};
}

struct Node {
  std::size_t first_row = 0;
  std::optional<std::size_t> row;
  std::vector<std::size_t> children;
  std::unordered_map<Id, std::size_t> indices;
};

std::size_t child(std::vector<Node> &nodes, std::size_t parent_index, Id id,
                  std::size_t row_index) {
  auto &parent = nodes[parent_index];
  const auto entry = parent.indices.try_emplace(id, nodes.size());
  const auto index = entry.first->second;
  if (entry.second) {
    parent.children.push_back(index);
    nodes.emplace_back();
    nodes.back().first_row = row_index;
  }
  return index;
}

const TraceRow &metadata(const Result &result, std::size_t row_index) {
  static const TraceRow empty{};
  return row_index < result.trace_rows.size() ? result.trace_rows[row_index] : empty;
}

std::vector<Node> build_tree(const Result &result, std::vector<std::size_t> *row_nodes = nullptr) {
  std::vector<Node> nodes(1);
  for (std::size_t row = 0; row < result.rows.size(); ++row) {
    const auto &trace = metadata(result, row);
    const auto fallback = -static_cast<Id>(row + 1);
    auto branch = child(nodes, 0, trace.origin_id > 0 ? trace.origin_id : fallback, row);
    const auto path = read_path(trace.argument_path);
    if (path.empty()) {
      branch = child(nodes, branch, fallback, row);
    } else {
      for (const auto argument : path) {
        branch = child(nodes, branch, argument, row);
      }
    }
    if (!nodes[branch].row) {
      nodes[branch].row = row;
    }
    if (row_nodes != nullptr) {
      row_nodes->push_back(branch);
    }
  }
  return nodes;
}

void location(std::ostream &output, std::string_view path, std::int64_t line,
              std::int64_t column = 0) {
  output << detail::display_text(path);
  if (line > 0) {
    output << ':' << line;
    if (column > 0) {
      output << ':' << column;
    }
  }
}

void function(std::ostream &output, std::string_view name, std::string_view parameter) {
  output << detail::display_text(name) << '(' << detail::display_text(parameter) << ')';
}

void visit_row_labels(const Result &result, const Fields &fields, const std::vector<Rule> &rules,
                      std::size_t row_index, std::optional<std::size_t> fanout,
                      const LabelVisitor &visit) {
  const auto builtin = result.builtin;
  const auto &row = result.rows[row_index];
  const auto path = fields.text(row, "path");
  const auto target = fields.text(row, "target_path");
  const bool trace = builtin == Builtin::trace;
  const bool locate_line = builtin == Builtin::locate && fields.contains("start_line");
  const auto crosses = trace && !path.empty() && !target.empty()
                           ? std::optional(path != target)
                           : std::nullopt;
  const auto hop = trace || builtin == Builtin::lifecycle
                       ? std::optional(static_cast<std::size_t>(fields.number(row, "hop")))
                       : std::nullopt;
  const bool calls = builtin == Builtin::calls_to || builtin == Builtin::calls_from;
  const auto name = fields.text(row, calls ? "caller" : "function_name");
  const auto callee = fields.text(row, "callee");
  const RuleFacts facts{builtin, hop, fanout, fields.text(row, "status"), name, callee, crosses};
  const bool call_location = trace || (locate_line && !callee.empty());
  const auto *line_field = locate_line ? "start_line" : "line";
  const auto *column_field = locate_line ? "start_column" : "column";
  if (call_location) {
    line_field = "call_line";
    column_field = "call_column";
  }
  const auto line = fields.number(row, line_field);
  const auto column =
      trace ? metadata(result, row_index).call_column : fields.number(row, column_field);
  for (const auto &rule : rules) {
    if (rule_matches(rule, facts)) {
      visit({row_index, rule.name, rule.message, path, line, column});
    }
  }
}

std::vector<std::size_t> trace_fanouts(const Result &result) {
  std::vector<std::size_t> row_nodes;
  row_nodes.reserve(result.rows.size());
  const auto nodes = build_tree(result, &row_nodes);
  std::vector<std::size_t> node_fanouts(nodes.size());
  for (const auto &parent : nodes) {
    for (const auto child : parent.children) {
      node_fanouts[child] = parent.children.size();
    }
  }
  for (auto &node : row_nodes) {
    node = node_fanouts[node];
  }
  return row_nodes;
}

class TreePrinter {
public:
  TreePrinter(std::ostream &output, const Result &result, const std::vector<Rule> &rules)
      : output_(&output), result_(&result), rules_(&rules), fields_(result.columns) {}

  void print(const std::vector<Node> &nodes) {
    for (const auto root_index : nodes.front().children) {
      const auto &root = nodes[root_index];
      const auto &row = result_->rows[root.first_row];
      const auto &trace = metadata(*result_, root.first_row);
      location(*output_, fields_.text(row, "origin_path"), trace.origin_line, trace.origin_column);
      *output_ << ' ';
      function(*output_, fields_.text(row, "origin_function"),
               fields_.text(row, "origin_parameter"));
      *output_ << '\n';
      children(nodes, root_index);
    }
  }

private:
  void children(const std::vector<Node> &nodes, std::size_t root) {
    struct Frame {
      std::size_t parent;
      std::size_t next_child = 0;
      std::size_t indent_size = 0;
    };
    std::vector<Frame> stack{{root}};
    std::string indent;
    while (!stack.empty()) {
      auto &frame = stack.back();
      const auto &parent = nodes[frame.parent];
      if (frame.next_child == parent.children.size()) {
        stack.pop_back();
        continue;
      }
      indent.resize(frame.indent_size);
      auto node_index = parent.children[frame.next_child++];
      // Fold a run of missing parents into one marker, preserving branch points.
      while (!nodes[node_index].row && nodes[node_index].children.size() == 1 &&
             !nodes[nodes[node_index].children.front()].row) {
        node_index = nodes[node_index].children.front();
      }
      const auto &node = nodes[node_index];
      const bool last = frame.next_child == parent.children.size();
      *output_ << indent << (last ? "└─ " : "├─ ");
      indent += last ? "   " : "│  ";
      if (node.row) {
        call(*node.row, indent, frame.parent != root && !parent.row);
        if (!rules_->empty() && result_->builtin == Builtin::trace) {
          visit_row_labels(*result_, fields_, *rules_, *node.row, parent.children.size(),
                           [&](const RuleLabel &label) {
                             *output_ << indent;
                             print_rule_label(*output_, label);
                             *output_ << '\n';
                           });
        }
      } else {
        omitted(nodes, node);
      }
      stack.push_back({node_index, 0, indent.size()});
    }
  }

  void omitted(const std::vector<Node> &nodes, const Node &node) {
    *output_ << "… [earlier hops omitted]";
    for (const auto child_index : node.children) {
      if (const auto &branch = nodes[child_index]; branch.row) {
        const auto &chain = metadata(*result_, *branch.row).parent_chain;
        if (!chain.empty()) {
          *output_ << ' ' << detail::display_text(chain);
        }
        break;
      }
    }
    *output_ << '\n';
  }

  void call(std::size_t row_index, std::string_view indent, bool parent_omitted) {
    const auto &row = result_->rows[row_index];
    const auto target = fields_.text(row, "target_function");
    const auto callee = fields_.text(row, "callee");
    if (target.empty()) {
      *output_ << detail::display_text(callee);
    } else {
      location(*output_, fields_.text(row, "target_path"), fields_.number(row, "target_line"));
      *output_ << ' ';
      function(*output_, target, fields_.text(row, "target_parameter"));
    }
    *output_ << " ← argument " << fields_.number(row, "argument_position") << ": "
             << detail::display_text(fields_.text(row, "argument"));
    const auto status = fields_.text(row, "status");
    if (!status.empty()) {
      *output_ << " [" << detail::display_text(status) << ']';
    }
    *output_ << '\n' << indent << "at ";
    location(*output_, fields_.text(row, "path"), fields_.number(row, "call_line"),
             metadata(*result_, row_index).call_column);
    if (!target.empty() && callee != target) {
      *output_ << "  call " << detail::display_text(callee);
    }
    const auto via = fields_.text(row, "via");
    if (!via.empty()) {
      *output_ << "  via " << detail::display_text(via);
    }
    *output_ << '\n';
    const auto breadcrumbs = fields_.text(row, "breadcrumbs");
    if (parent_omitted && !breadcrumbs.empty()) {
      constexpr std::size_t path_display_limit = 240;
      *output_ << indent << "path " << detail::display_text(breadcrumbs, path_display_limit)
               << '\n';
    }
  }

  std::ostream *output_;
  const Result *result_;
  const std::vector<Rule> *rules_;
  Fields fields_;
};
} // namespace

void visit_rule_labels(const Result &result, const std::vector<Rule> &rules,
                       const LabelVisitor &visit) {
  if (rules.empty() || result.builtin == Builtin::none || result.rows.empty()) {
    return;
  }
  const bool wants_fanout =
      result.builtin == Builtin::trace &&
      std::any_of(rules.begin(), rules.end(), [](const Rule &rule) { return rule.fanout.has_value(); });
  const auto fanouts = wants_fanout ? trace_fanouts(result) : std::vector<std::size_t>{};
  const Fields fields(result.columns);
  for (std::size_t row = 0; row < result.rows.size(); ++row) {
    visit_row_labels(result, fields, rules, row,
                     wants_fanout ? std::optional(fanouts[row]) : std::nullopt, visit);
  }
}

void print_rule_label(std::ostream &output, const RuleLabel &label) {
  output << "label [" << detail::display_text(label.name) << "] "
         << detail::display_text(label.message);
}

void print_tree(std::ostream &output, const Result &result, const std::vector<Rule> &rules) {
  TreePrinter(output, result, rules).print(build_tree(result));
  if (result.rows.empty() && !result.truncated) {
    output << "No matching hops.\n";
  }
}
} // namespace sq
