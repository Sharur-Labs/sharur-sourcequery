#include "tree.hpp"

#include "cli.hpp"
#include "sql.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <ostream>
#include <unordered_map>
#include <unordered_set>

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

  std::optional<Id> integer(const Row &row, std::string_view name) const {
    const auto *value = std::get_if<Id>(find(row, name));
    return value == nullptr ? std::nullopt : std::optional(*value);
  }

  Id number(const Row &row, std::string_view name) const {
    return integer(row, name).value_or(0);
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
  std::size_t parent = 0;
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
    nodes.back().parent = parent_index;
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

RuleFacts row_facts(Builtin builtin, const Row &row, const Fields &fields,
                    std::optional<std::size_t> fanout = std::nullopt) {
  const auto path = fields.text(row, "path");
  const auto target = fields.text(row, "target_path");
  const bool trace = builtin == Builtin::trace;
  const bool lifecycle = builtin == Builtin::lifecycle;
  const auto crosses = trace && !path.empty() && !target.empty()
                           ? std::optional(path != target)
                           : std::nullopt;
  const auto hop = trace || lifecycle
                       ? std::optional(static_cast<std::size_t>(fields.number(row, "hop")))
                       : std::nullopt;
  const bool calls = builtin == Builtin::calls_to || builtin == Builtin::calls_from;
  const auto name = fields.text(row, calls ? "caller" : "function_name");
  const auto kind = lifecycle ? fields.text(row, "kind") : std::string_view{};
  std::string_view input;
  if (trace || builtin == Builtin::locate) {
    input = fields.text(row, "parameter");
  } else if (lifecycle && kind == "parameter") {
    input = fields.text(row, "symbol");
  }
  return {builtin, hop, fanout, fields.text(row, "status"), name, fields.text(row, "callee"),
          crosses, kind, input, path,
          builtin == Builtin::arithmetic ? fields.text(row, "kind") : std::string_view{},
          builtin == Builtin::arithmetic ? fields.text(row, "operation") : std::string_view{}};
}

std::size_t trace_fanout(const std::vector<Node> &nodes, std::size_t node) {
  return nodes[nodes[node].parent].children.size();
}

bool trace_matches(const Rule &rule, RuleFacts facts, const Result &result, const Fields &fields,
                   const std::vector<Node> &nodes, std::size_t node) {
  for (auto step = rule.then.rbegin(); step != rule.then.rend(); ++step) {
    if (!rule_matches(*step, facts)) {
      return false;
    }
    node = nodes[node].parent;
    const auto parent = nodes[node].row;
    if (!parent) {
      return false;
    }
    facts = row_facts(result.builtin, result.rows[*parent], fields, trace_fanout(nodes, node));
  }
  return rule_matches(rule, facts);
}

struct LifecycleRuleRow {
  RuleFacts facts;
  std::optional<Id> id, parent;
  bool cycle;
};

using RowMatches = std::vector<std::vector<std::size_t>>;

void match_lifecycle(const Rule &rule, std::size_t rule_index,
                     const std::vector<LifecycleRuleRow> &rows, RowMatches &matches) {
  std::unordered_set<Id> previous, next;
  for (const auto &row : rows) {
    if (row.id && !row.cycle && rule_matches(rule, row.facts)) {
      previous.insert(*row.id);
    }
  }
  for (std::size_t step = 0; step < rule.then.size() && !previous.empty(); ++step) {
    const bool last = step + 1 == rule.then.size();
    for (std::size_t index = 0; index < rows.size(); ++index) {
      const auto &row = rows[index];
      if (!row.parent || previous.count(*row.parent) == 0 ||
          !rule_matches(rule.then[step], row.facts)) {
        continue;
      }
      if (last) {
        matches[index].push_back(rule_index);
      } else if (row.id && !row.cycle) {
        next.insert(*row.id);
      }
    }
    // Rows with the same event ID can represent different incoming edges.
    // Merge only after the entire step so each scan follows exactly one edge.
    previous.swap(next);
    next.clear();
  }
}

class RuleLabels {
public:
  RuleLabels(const Result &result, const Fields &fields, const std::vector<Rule> &rules)
      : result_(result), fields_(fields), rules_(rules) {
    if (result_.builtin != Builtin::lifecycle || result_.rows.empty()) {
      return;
    }
    std::vector<LifecycleRuleRow> rows;
    for (std::size_t index = 0; index < rules_.size(); ++index) {
      const auto &rule = rules_[index];
      if (rule.then.empty() || rule.builtin != Builtin::lifecycle) {
        continue;
      }
      if (lifecycle_matches_.empty()) {
        lifecycle_matches_.resize(result_.rows.size());
        rows.reserve(result_.rows.size());
        for (const auto &row : result_.rows) {
          rows.push_back({row_facts(result_.builtin, row, fields_), fields_.integer(row, "id"),
                          fields_.integer(row, "parent"), fields_.text(row, "via") == "cycle"});
        }
      }
      match_lifecycle(rule, index, rows, lifecycle_matches_);
    }
  }

  void visit(std::size_t row_index, const LabelVisitor &visitor,
             const std::vector<Node> *nodes = nullptr, std::size_t node = 0) const {
    const auto &row = result_.rows[row_index];
    const auto fanout = nodes == nullptr ? std::nullopt : std::optional(trace_fanout(*nodes, node));
    const auto facts = row_facts(result_.builtin, row, fields_, fanout);
    const auto &connected =
        lifecycle_matches_.empty() ? no_matches_ : lifecycle_matches_[row_index];
    auto match = connected.begin();
    for (std::size_t index = 0; index < rules_.size(); ++index) {
      const auto &rule = rules_[index];
      bool applies;
      if (rule.then.empty()) {
        applies = rule_matches(rule, facts);
      } else if (nodes != nullptr && rule.builtin == Builtin::trace) {
        applies = trace_matches(rule, facts, result_, fields_, *nodes, node);
      } else {
        applies = match != connected.end() && *match == index;
        if (applies) {
          ++match;
        }
      }
      if (applies) {
        emit(row_index, row, facts, rule, visitor);
      }
    }
  }

private:
  void emit(std::size_t row_index, const Row &row, const RuleFacts &facts, const Rule &rule,
            const LabelVisitor &visit) const {
    const bool trace = result_.builtin == Builtin::trace;
    const bool locate_line = result_.builtin == Builtin::locate && fields_.contains("start_line");
    const bool call_location = trace || (locate_line && !facts.callee.empty());
    const auto *line_field = call_location ? "call_line" : locate_line ? "start_line" : "line";
    const auto *column_field =
        call_location ? "call_column" : locate_line ? "start_column" : "column";
    const auto line = fields_.number(row, line_field);
    const auto column = trace ? metadata(result_, row_index).call_column
                              : fields_.number(row, column_field);
    visit({row_index, rule.name, rule.message, facts.path, line, column});
  }

  const Result &result_;
  const Fields &fields_;
  const std::vector<Rule> &rules_;
  RowMatches lifecycle_matches_;
  const std::vector<std::size_t> no_matches_;
};

class TreePrinter {
public:
  TreePrinter(std::ostream &output, const Result &result, const std::vector<Rule> &rules)
      : output_(&output), result_(&result),
        show_labels_(!rules.empty() && result.builtin == Builtin::trace),
        fields_(result.columns), labels_(result, fields_, rules) {}

  void print(const std::vector<Node> &nodes, QueryEngine *engine) {
    for (const auto root_index : nodes.front().children) {
      const auto &root = nodes[root_index];
      const auto &row = result_->rows[root.first_row];
      const auto &trace = metadata(*result_, root.first_row);
      location(*output_, fields_.text(row, "origin_path"), trace.origin_line, trace.origin_column);
      *output_ << ' ';
      function(*output_, fields_.text(row, "origin_function"),
               fields_.text(row, "origin_parameter"));
      guard(row, "origin_preprocessor");
      *output_ << '\n';
      if (trace.origin_parameter_line > 0) {
        *output_ << "   parameter " << detail::display_text(fields_.text(row, "origin_parameter"))
                 << " at ";
        location(*output_, fields_.text(row, "origin_path"), trace.origin_parameter_line,
                 trace.origin_parameter_column);
        *output_ << '\n';
      }
      if (engine != nullptr) {
        for (const auto &site : engine->trace_callers(trace.origin_id)) {
          *output_ << "   from " << detail::display_text(site.function_name) << " argument "
                   << site.argument_position << ": " << detail::display_text(site.argument_preview)
                   << " at ";
          location(*output_, site.path, site.argument_line, site.argument_column);
          *output_ << '\n';
        }
      }
      children(nodes, root_index);
    }
  }

private:
  void guard(const Row &row, std::string_view field) const {
    if (const auto text = fields_.text(row, field); !text.empty()) {
      *output_ << " [" << detail::display_text(text) << ']';
    }
  }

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
        if (show_labels_) {
          labels_.visit(*node.row, [&](const RuleLabel &label) {
            *output_ << indent;
            print_rule_label(*output_, label);
            *output_ << '\n';
          }, &nodes, node_index);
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

  void provenance(const Row &row, const TraceRow &trace, std::string_view indent) const {
    const auto path = fields_.text(row, "path");
    auto aliases = fields_.text(row, "via");
    constexpr std::string_view separator = " -> ";
    for (const auto &site : trace.alias_sites) {
      if (aliases.empty()) {
        break;
      }
      const auto end = aliases.find(separator);
      if (site.line > 0) {
        *output_ << indent << "assigned " << detail::display_text(aliases.substr(0, end)) << " at ";
        location(*output_, path, site.line, site.column);
        *output_ << '\n';
      }
      if (end == std::string_view::npos) {
        break;
      }
      aliases.remove_prefix(end + separator.size());
    }

    if (const auto text = fields_.text(row, "assignment_preprocessor"); !text.empty()) {
      *output_ << indent << "assignment guards " << detail::display_text(text) << '\n';
    }
    if (trace.argument_line > 0) {
      *output_ << indent << "argument at ";
      location(*output_, path, trace.argument_line, trace.argument_column);
      const auto target = fields_.text(row, "target_parameter");
      if (!target.empty() && trace.target_parameter_column > 0) {
        *output_ << " → parameter " << detail::display_text(target) << " at ";
        location(*output_, fields_.text(row, "target_path"), fields_.number(row, "target_line"),
                 trace.target_parameter_column);
      }
      *output_ << '\n';
    }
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
      guard(row, "target_preprocessor");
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
    guard(row, "preprocessor");
    if (!target.empty() && callee != target) {
      *output_ << "  call " << detail::display_text(callee);
    }
    const auto via = fields_.text(row, "via");
    if (!via.empty()) {
      *output_ << "  via " << detail::display_text(via);
    }
    *output_ << '\n';
    provenance(row, metadata(*result_, row_index), indent);
    const auto breadcrumbs = fields_.text(row, "breadcrumbs");
    if (parent_omitted && !breadcrumbs.empty()) {
      constexpr std::size_t path_display_limit = 240;
      *output_ << indent << "path " << detail::display_text(breadcrumbs, path_display_limit)
               << '\n';
    }
  }

  std::ostream *output_;
  const Result *result_;
  bool show_labels_;
  Fields fields_;
  RuleLabels labels_;
};
} // namespace

void visit_rule_labels(const Result &result, const std::vector<Rule> &rules,
                       const LabelVisitor &visit) {
  if (rules.empty() || result.builtin == Builtin::none || result.rows.empty()) {
    return;
  }
  const Fields fields(result.columns);
  const RuleLabels labels(result, fields, rules);
  const bool needs_tree = result.builtin == Builtin::trace &&
      std::any_of(rules.begin(), rules.end(), [](const Rule &rule) {
        return (!rule.builtin || rule.builtin == Builtin::trace) &&
               (rule.fanout || !rule.then.empty());
      });
  if (needs_tree) {
    std::vector<std::size_t> row_nodes;
    row_nodes.reserve(result.rows.size());
    const auto nodes = build_tree(result, &row_nodes);
    for (std::size_t row = 0; row < result.rows.size(); ++row) {
      labels.visit(row, visit, &nodes, row_nodes[row]);
    }
    return;
  }
  for (std::size_t row = 0; row < result.rows.size(); ++row) {
    labels.visit(row, visit);
  }
}

void print_rule_label(std::ostream &output, const RuleLabel &label) {
  output << "label [" << detail::display_text(label.name) << "] "
         << detail::display_text(label.message);
}

void print_tree(std::ostream &output, const Result &result, const std::vector<Rule> &rules,
                QueryEngine *engine) {
  TreePrinter(output, result, rules).print(build_tree(result), engine);
  if (result.rows.empty() && !result.truncated) {
    output << "No matching hops.\n";
  }
}
} // namespace sq
