#include "tree.hpp"

#include "cli.hpp"
#include "sql.hpp"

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
  std::vector<Node> children;
  std::unordered_map<Id, std::size_t> indices;
};

Node &child(Node &parent, Id id, std::size_t row_index) {
  const auto entry = parent.indices.try_emplace(id, parent.children.size());
  if (entry.second) {
    parent.children.emplace_back();
    parent.children.back().first_row = row_index;
  }
  return parent.children[entry.first->second];
}

const TraceRow &metadata(const Result &result, std::size_t row_index) {
  static const TraceRow empty{};
  return row_index < result.trace_rows.size() ? result.trace_rows[row_index] : empty;
}

Node build_tree(const Result &result) {
  Node tree;
  for (std::size_t row = 0; row < result.rows.size(); ++row) {
    const auto &trace = metadata(result, row);
    const auto fallback = -static_cast<Id>(row + 1);
    auto *branch = &child(tree, trace.origin_id > 0 ? trace.origin_id : fallback, row);
    const auto path = read_path(trace.argument_path);
    if (path.empty()) {
      branch = &child(*branch, fallback, row);
    } else {
      for (const auto argument : path) {
        branch = &child(*branch, argument, row);
      }
    }
    if (!branch->row) {
      branch->row = row;
    }
  }
  return tree;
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

class TreePrinter {
public:
  TreePrinter(std::ostream &output, const Result &result)
      : output_(&output), result_(&result), fields_(result.columns) {}

  void print(const Node &tree) {
    for (const auto &root : tree.children) {
      const auto &row = result_->rows[root.first_row];
      const auto &trace = metadata(*result_, root.first_row);
      const bool cross = result_->cross_trace;
      location(*output_, fields_.text(row, cross ? "origin_path" : "path"), trace.origin_line,
               trace.origin_column);
      *output_ << ' ';
      function(*output_, fields_.text(row, cross ? "origin_function" : "function_name"),
               fields_.text(row, cross ? "origin_parameter" : "parameter"));
      *output_ << '\n';
      children(root, "", false);
    }
  }

private:
  void children(const Node &parent, const std::string &indent, bool parent_omitted) {
    for (std::size_t index = 0; index < parent.children.size(); ++index) {
      const auto *node = &parent.children[index];
      // Fold a run of missing parents into one marker, preserving branch points.
      while (!node->row && node->children.size() == 1 && !node->children.front().row) {
        node = &node->children.front();
      }
      const bool last = index + 1 == parent.children.size();
      *output_ << indent << (last ? "└─ " : "├─ ");
      const auto nested = indent + (last ? "   " : "│  ");
      if (node->row) {
        call(*node->row, nested, parent_omitted);
      } else {
        omitted(*node);
      }
      children(*node, nested, !node->row);
    }
  }

  void omitted(const Node &node) {
    *output_ << "… [earlier hops omitted]";
    for (const auto &branch : node.children) {
      if (branch.row) {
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
  Fields fields_;
};
} // namespace

void print_tree(std::ostream &output, const Result &result) {
  TreePrinter(output, result).print(build_tree(result));
  if (result.trace_limited) {
    output << "Trace limited by LIMIT.\n";
  } else if (result.rows.empty() && !result.truncated) {
    output << "No matching hops.\n";
  }
}
} // namespace sq
