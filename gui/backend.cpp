#include "backend.hpp"

#include "cli.hpp"
#include "sql.hpp"
#include "source_cache.hpp"
#include "tree.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <algorithm>
#include <map>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace sq::gui {
namespace {
using Row = std::vector<Value>;

QString signature(const QString &function, const QString &parameter) {
  return function + "(" + parameter + ")";
}

// Keep table column names at the boundary between SQLite and the native widgets.
TraceNode readNode(const Result &result, std::size_t index, TraceResult::Detail detail) {
  const Row &row = result.rows.at(index);
  const auto cell = [&](std::string_view column) -> const Value & {
    const auto found = std::find(result.columns.begin(), result.columns.end(), column);
    return row.at(static_cast<std::size_t>(found - result.columns.begin()));
  };
  const auto text = [&](std::string_view column) {
    const auto *value = std::get_if<std::string>(&cell(column));
    return value ? QString::fromStdString(*value) : QString{};
  };
  const auto number = [&](std::string_view column) {
    const auto *value = std::get_if<std::int64_t>(&cell(column));
    return value ? static_cast<int>(*value) : 0;
  };
  TraceNode node;
  node.callee = text("callee");
  const auto target = text("target_function");
  node.name = target.isEmpty() ? node.callee : signature(target, text("target_parameter"));
  node.status = text("status");
  node.argument = text("argument");
  node.argumentPosition = number("argument_position");
  node.location = {text("path"), number("call_line"),
                   static_cast<int>(result.trace_rows.at(index).call_column)};
  if (detail == TraceResult::Detail::full) {
    node.breadcrumbs = text("breadcrumbs");
    node.via = text("via");
    node.target = {text("target_path"), number("target_line"),
                   static_cast<int>(result.trace_rows.at(index).target_parameter_column)};
  }
  return node;
}

class LocalSnapshot final : public QuerySnapshot {
public:
  LocalSnapshot(std::vector<SourceFile> sources, std::vector<Rule> rules,
                const std::function<bool()> &cancelled)
      : engine_(std::move(sources), cancelled, CallGraphIndex::enabled),
        rules_(std::move(rules)) {}

  std::unique_ptr<QueryEngine> reader() const override {
    const std::lock_guard lock(readerMutex_);
    return engine_.reader();
  }

  std::shared_ptr<const CodeGraph> codeGraph() const override {
    // Avoid copying the in-memory database for the map. Serialize with backups.
    const std::lock_guard lock(readerMutex_);
    return engine_.code_graph();
  }

  const std::vector<Rule> &rules() const override { return rules_; }

private:
  QueryEngine engine_;
  const std::vector<Rule> rules_;
  mutable std::mutex readerMutex_;
};

class LocalBackend final : public Backend {
  const QString cacheDirectory_;
  mutable std::mutex snapshotMutex_;
  std::shared_ptr<const QuerySnapshot> active_;
  std::uint64_t generation_ = 0;

public:
  explicit LocalBackend(QString cache) : cacheDirectory_(std::move(cache)) {}

  Workspace index(const QString &directory, IndexCancellation *cancellation) override {
    const auto cancelled = [cancellation] { return cancellation && cancellation->cancelled(); };
    const auto checkCancelled = [&] {
      if (cancelled()) {
        throw DiscoveryCancelled();
      }
    };
    checkCancelled();
    Workspace workspace;
    workspace.root = QDir(directory).canonicalPath();
    if (directory.isEmpty() || workspace.root.isEmpty() || !QDir(workspace.root).exists()) {
      throw QueryError("Select an existing project directory.");
    }
    std::ostringstream warnings;
    std::mutex digestMutex;
    std::unordered_map<std::string, QByteArray> digests;
    std::vector<Rule> rules;
    std::optional<SourceCache> cache;
    if (!cacheDirectory_.isEmpty()) {
      cache.emplace(QFile::encodeName(cacheDirectory_).toStdString(),
                    QFile::encodeName(workspace.root).toStdString());
    }
    auto sources = discover(
        QFile::encodeName(workspace.root).toStdString(), warnings, &rules,
        [&](std::string_view path, std::string_view bytes) {
          const QByteArrayView view(bytes.data(), static_cast<qsizetype>(bytes.size()));
          auto digest = QCryptographicHash::hash(view, QCryptographicHash::Sha256);
          const std::lock_guard lock(digestMutex);
          digests.emplace(path, std::move(digest));
        }, DiscoveryOptions{cache ? &*cache : nullptr, cancelled});
    checkCancelled();
    workspace.files.reserve(sources.size());
    const auto discoveryWarnings = warnings.str();
    workspace.coverage = pack_coverage(sources, static_cast<std::size_t>(
        std::count(discoveryWarnings.begin(), discoveryWarnings.end(), '\n')));
    for (const auto &source : sources) {
      checkCancelled();
      File file{QString::fromStdString(source.path),
                QString::fromStdString(source.language),
                {},
                std::move(digests.at(source.path))};
      for (const auto &item : source.functions) {
        Function fn{QString::fromStdString(item.name), {file.path, item.line, item.column}, {}};
        for (const auto &parameter : item.parameters) {
          fn.parameters.push_back(
              {QString::fromStdString(parameter.name), fn.name, fn.location, parameter.position,
               {file.path, parameter.line, parameter.column}});
        }
        file.functions.push_back(std::move(fn));
      }
      workspace.files.push_back(std::move(file));
    }
    if (workspace.coverage.parse_error_files != 0) {
      warnings << workspace.coverage.parse_error_files << " file(s) with parse errors. Results may be incomplete.";
    }
    workspace.warnings = QString::fromStdString(warnings.str()).trimmed();
    // Only replace a working session after the entire index is available.
    checkCancelled();
    auto replacement = std::make_shared<LocalSnapshot>(std::move(sources), std::move(rules), cancelled);
    {
      const std::lock_guard lock(snapshotMutex_);
      if (cancellation && !cancellation->tryPublish()) {
        throw DiscoveryCancelled();
      }
      active_ = std::move(replacement);
      workspace.generation = ++generation_;
    }
    return workspace;
  }

  std::shared_ptr<const QuerySnapshot> snapshot() const override {
    const std::lock_guard lock(snapshotMutex_);
    return active_;
  }

  TraceResult trace(const Parameter &parameter) override {
    const auto current = snapshot();
    if (!current) {
      throw QueryError("Open a project and choose a parameter.");
    }
    auto engine = current->reader();
    const Bindings bindings{{"param", parameter.name.toStdString()},
                            {"fn", parameter.function.toStdString()},
                            {"path", parameter.location.path.toStdString()},
                            {"line", std::int64_t(parameter.location.line)},
                            {"col", std::int64_t(parameter.location.column)},
                            {"pos", std::int64_t(parameter.position)}};
    const auto origin = engine->query(R"sql(
SELECT p.id FROM parameters AS p
JOIN functions AS f ON f.id = p.function_id
JOIN files ON files.id = f.file_id
WHERE files.path = :path AND f.name = :fn AND f.line = :line AND f.column = :col
AND p.name = :param AND p.position = :pos
)sql",
                                       bindings);
    if (origin.rows.size() != 1) {
      throw QueryError("The selected parameter is unavailable. Reload the project.");
    }
    const auto id = std::get<std::int64_t>(origin.rows.front().front());
    TraceResult trace{parameter, engine->trace_parameter(id), {}};
    visit_rule_labels(trace.rows, current->rules(), [&](const RuleLabel &label) {
      trace.labels[label.row].append(QStringLiteral("%1 — %2")
          .arg(QString::fromUtf8(label.name.data(), static_cast<qsizetype>(label.name.size())),
               QString::fromUtf8(label.message.data(), static_cast<qsizetype>(label.message.size()))));
    });
    return trace;
  }
};
} // namespace

TraceNode TraceResult::origin() const {
  TraceNode node;
  node.name = signature(parameter.function, parameter.name);
  node.location = parameter.declaration;
  node.target = node.location;
  node.status = QStringLiteral("origin");
  return node;
}

TraceNode TraceResult::hop(std::size_t row, Detail detail) const {
  auto node = readNode(rows, row, detail);
  if (detail == Detail::full) {
    if (const auto label = labels.find(row); label != labels.end()) node.ruleLabels = label->second;
  }
  return node;
}

TraceTreeModel::TraceTreeModel(QStringList headers, QObject *parent)
    : QAbstractItemModel(parent), headers_(std::move(headers)) {
  build(nullptr);
}

void TraceTreeModel::build(const Result *result, const TraceCallers *callers, bool singleOrigin) {
  nodes_ = std::vector<Node>{{0, 0, 0, Kind::empty}};
  children_ = std::vector<int>{};
  if (!result) return;
  struct Links { int first = 0, last = 0, next = 0; };
  std::vector<Links> links(1);
  const auto add = [&](int parent, Kind kind, std::size_t row) {
    const auto index = static_cast<int>(nodes_.size());
    auto &children = links[parent];
    if (children.last) {
      links[children.last].next = index;
    } else {
      children.first = index;
    }
    children.last = index;
    const auto position = nodes_[parent].count++;
    nodes_.push_back({row, parent, position, kind});
    links.emplace_back();
    return index;
  };
  nodes_.reserve(result->rows.size() + 2);
  links.reserve(result->rows.size() + 2);
  if (result->rows.empty()) add(0, singleOrigin ? Kind::origin : Kind::empty, 0);
  std::map<std::int64_t, int> origins;
  // Path keys point into the native rows. The lookup exists only during construction.
  std::map<int, std::unordered_map<std::string_view, int>> paths;
  std::vector<std::string_view> missing;
  for (std::size_t row = 0; row < result->rows.size(); ++row) {
    const auto &trace = result->trace_rows.at(row);
    const auto id = trace.origin_id > 0 ? trace.origin_id : -static_cast<std::int64_t>(row + 1);
    auto [origin, inserted] = origins.try_emplace(id, 0);
    if (inserted) origin->second = add(0, Kind::origin, row);
    const auto root = origin->second;
    const std::string_view path = trace.argument_path;
    if (path.empty()) {
      add(root, Kind::hop, row);
      continue;
    }
    auto &branches = paths[root];
    missing.clear();
    int parent = root;
    for (auto branch = path;;) {
      const auto found = branches.find(branch);
      if (found != branches.end()) {
        parent = found->second;
        break;
      }
      missing.push_back(branch);
      const auto separator = branch.rfind('/');
      if (separator == std::string_view::npos) break;
      branch = branch.substr(0, separator);
    }
    for (auto branch = missing.rbegin(); branch != missing.rend(); ++branch) {
      parent = add(parent, Kind::missing, row);
      branches.emplace(*branch, parent);
    }
    auto &hop = nodes_[parent];
    hop.kind = Kind::hop;
    hop.row = row;
  }
  if (callers) {
    for (const auto &[id, sites] : *callers) {
      if (sites.empty()) continue;
      const auto origin = origins.find(id);
      if (origin == origins.end()) continue;
      const auto group = add(origin->second, Kind::callers, nodes_[origin->second].row);
      for (std::size_t site = 0; site < sites.size(); ++site) add(group, Kind::caller, site);
    }
  }
  children_.reserve(nodes_.size() - 1);
  for (std::size_t index = 0; index < nodes_.size(); ++index) {
    nodes_[index].first = static_cast<int>(children_.size());
    for (int child = links[index].first; child; child = links[child].next) children_.push_back(child);
  }
}

const TraceTreeModel::Node &TraceTreeModel::node(const QModelIndex &index) const {
  return nodes_.at(index.internalId());
}

const TraceTreeModel::Node &TraceTreeModel::parentNode(const Node &child) const {
  return nodes_.at(child.parent);
}

QModelIndex TraceTreeModel::index(int row, int column, const QModelIndex &parent) const {
  if (!hasIndex(row, column, parent)) return {};
  return createIndex(row, column, static_cast<quintptr>(children_.at(node(parent).first + row)));
}

QModelIndex TraceTreeModel::parent(const QModelIndex &index) const {
  if (!index.isValid()) return {};
  const auto parent = node(index).parent;
  if (!parent) return {};
  return createIndex(nodes_[parent].position, 0, static_cast<quintptr>(parent));
}

int TraceTreeModel::rowCount(const QModelIndex &parent) const {
  return parent.column() > 0 ? 0 : node(parent).count;
}

int TraceTreeModel::columnCount(const QModelIndex &) const {
  return static_cast<int>(headers_.size());
}

QVariant TraceTreeModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation == Qt::Horizontal && role == Qt::DisplayRole) return headers_.value(section);
  return QAbstractItemModel::headerData(section, orientation, role);
}

std::unique_ptr<Backend> makeBackend(QString cacheDirectory) {
  return std::make_unique<LocalBackend>(std::move(cacheDirectory));
}
} // namespace sq::gui
