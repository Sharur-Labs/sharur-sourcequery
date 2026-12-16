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
TraceNode readNode(const Result &result, std::size_t index) {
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
  node.name = text("target_function").isEmpty()
                  ? node.callee
                  : signature(text("target_function"), text("target_parameter"));
  node.status = text("status");
  node.argument = text("argument");
  node.argumentPosition = number("argument_position");
  node.breadcrumbs = text("breadcrumbs");
  node.via = text("via");
  node.location = {text("path"), number("call_line"),
                   static_cast<int>(result.trace_rows.at(index).call_column)};
  node.target = {text("target_path"), number("target_line"),
                 static_cast<int>(result.trace_rows.at(index).target_parameter_column)};
  return node;
}

class LocalSnapshot final : public QuerySnapshot {
public:
  LocalSnapshot(std::vector<SourceFile> sources, std::vector<Rule> rules)
      : engine_(std::move(sources)), rules_(std::move(rules)) {}

  std::unique_ptr<QueryEngine> reader() const override {
    const std::lock_guard lock(readerMutex_);
    return engine_.reader();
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
    // The SQLite build has no cancellation hook. A cancel during it still
    // prevents the new snapshot from being published.
    auto replacement = std::make_shared<LocalSnapshot>(std::move(sources), std::move(rules));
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
    const auto result = engine->trace_parameter(id);
    std::map<std::size_t, QStringList> labels;
    visit_rule_labels(result, current->rules(), [&](const RuleLabel &label) {
      labels[label.row].append(QStringLiteral("%1 — %2")
          .arg(QString::fromUtf8(label.name.data(), static_cast<qsizetype>(label.name.size())),
               QString::fromUtf8(label.message.data(), static_cast<qsizetype>(label.message.size()))));
    });
    TraceResult tree;
    tree.root.name = signature(parameter.function, parameter.name);
    tree.root.location = parameter.declaration;
    tree.root.target = tree.root.location;
    tree.root.status = "origin";

    // TRACE returns parents before children. Store child indexes, never pointers
    // to vector elements that could move when a sibling is inserted.
    std::map<std::string, std::vector<std::size_t>> routes;
    routes.emplace("", std::vector<std::size_t>{});
    for (std::size_t index = 0; index < result.rows.size(); ++index) {
      const auto &route = result.trace_rows.at(index);
      if (route.origin_id != id || routes.count(route.argument_path) != 0) {
        continue;
      }
      const auto slash = route.argument_path.rfind('/');
      const auto parentKey = slash == std::string::npos ? "" : route.argument_path.substr(0, slash);
      auto path = routes.at(parentKey);
      auto *parent = &tree.root;
      for (const auto child : path) {
        parent = &parent->children.at(child);
      }
      path.push_back(parent->children.size());
      auto node = readNode(result, index);
      if (auto label = labels.find(index); label != labels.end()) {
        node.ruleLabels = std::move(label->second);
      }
      parent->children.push_back(std::move(node));
      routes.emplace(route.argument_path, std::move(path));
    }
    return tree;
  }
};
} // namespace

std::unique_ptr<Backend> makeBackend(QString cacheDirectory) {
  return std::make_unique<LocalBackend>(std::move(cacheDirectory));
}
} // namespace sq::gui
