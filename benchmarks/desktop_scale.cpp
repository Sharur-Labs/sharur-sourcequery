#include "window.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QLocale>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeView>

#include <atomic>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <thread>

#include <sys/resource.h>

namespace {

using Clock = std::chrono::steady_clock;
using Milliseconds = std::chrono::duration<double, std::milli>;

constexpr int filesPerDirectory = 250;
constexpr int navigationFiles = 2;

void require(bool condition, const std::string &message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Widget> Widget &control(QWidget &window, const char *name) {
  auto *widget = window.findChild<Widget *>(QString::fromLatin1(name));
  require(widget != nullptr, std::string("Missing desktop control: ") + name);
  return *widget;
}

template <typename Condition> void waitFor(Condition ready, const std::string &message) {
  const auto deadline = Clock::now() + std::chrono::minutes(2);
  do {
    QApplication::processEvents(QEventLoop::AllEvents);
    if (ready()) {
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while (Clock::now() < deadline);
  throw std::runtime_error(message);
}

double peakRssMiB() {
  rusage usage{};
  require(getrusage(RUSAGE_SELF, &usage) == 0, "Could not read process peak RSS");
#if defined(__APPLE__)
  return usage.ru_maxrss / (1024.0 * 1024.0);
#else
  return usage.ru_maxrss / 1024.0;
#endif
}

void metric(const char *phase, const char *name, Milliseconds elapsed) {
  std::cout << phase << '\t' << name << '\t' << elapsed.count() << '\t' << peakRssMiB()
            << std::endl;
}

void write(const QDir &root, const QString &path, const QByteArray &bytes) {
  QFile file(root.filePath(path));
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush(),
          "Could not write fixture file " + path.toStdString());
}

void writePivot(const QDir &root, const QByteArray &target) {
  write(root, QStringLiteral("navigation/pivot.js"),
        "function prepare(value) { return value; }\n"
        "function publish(value) { return value; }\n"
        "export function pivot(value) { return " + target + "(value); }\n");
}

void generate(const QDir &root, int files) {
  require(root.mkdir(QStringLiteral("navigation")), "Could not create navigation directory");
  writePivot(root, "prepare");
  write(root, QStringLiteral("navigation/entry.js"),
        "import { pivot } from './pivot.js';\n"
        "export function entry(value) { return pivot(value); }\n");

  for (int i = 0; i < files - navigationFiles; ++i) {
    const auto directory =
        QStringLiteral("modules-%1").arg(i / filesPerDirectory, 3, 10, QLatin1Char('0'));
    if (i % filesPerDirectory == 0) {
      require(root.mkdir(directory), "Could not create fixture directory");
    }
    const auto path = directory + QStringLiteral("/module-%1").arg(i, 6, 10, QLatin1Char('0'));
    const auto suffix = QByteArray::number(i);
    const auto leaf = "leaf_" + suffix;
    const auto run = "run_" + suffix;
    switch (i % 3) {
    case 0:
      write(root, path + QStringLiteral(".cpp"),
            "int " + leaf + "(int value) { return value + 1; }\n"
            "int " + run + "(int value) { return " + leaf + "(value); }\n");
      break;
    case 1:
      write(root, path + QStringLiteral(".js"),
            "function " + leaf + "(value) { return value + 1; }\n"
            "function " + run + "(value) { return " + leaf + "(value); }\n");
      break;
    case 2:
      write(root, path + QStringLiteral(".py"),
            "def " + leaf + "(value):\n    return value + 1\n\n"
            "def " + run + "(value):\n    return " + leaf + "(value)\n");
      break;
    }
  }
}

// The real Window owns this backend. Measure the index call on its worker thread.
class TimedBackend final : public sq::gui::Backend {
public:
  explicit TimedBackend(const QString &cache) : backend_(sq::gui::makeBackend(cache)) {}

  sq::gui::Workspace index(const QString &directory, sq::gui::IndexCancellation *cancel) override {
    const auto start = Clock::now();
    auto workspace = backend_->index(directory, cancel);
    indexTime_ = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    return workspace;
  }

  sq::gui::TraceResult trace(const sq::gui::Parameter &parameter) override {
    return backend_->trace(parameter);
  }

  std::shared_ptr<const sq::gui::QuerySnapshot> snapshot() const override {
    return backend_->snapshot();
  }

  Milliseconds indexTime() const { return std::chrono::nanoseconds(indexTime_.load()); }

private:
  std::unique_ptr<sq::gui::Backend> backend_;
  std::atomic<std::int64_t> indexTime_{0};
};

QModelIndex findRow(const QAbstractItemModel &model, const QModelIndex &parent,
                    const QString &text) {
  for (int row = 0; row < model.rowCount(parent); ++row) {
    const auto index = model.index(row, 0, parent);
    if (index.data().toString() == text) {
      return index;
    }
  }
  throw std::runtime_error("Missing repository row: " + text.toStdString());
}

void selectPivot(QTreeView &tree) {
  const auto &model = *tree.model();
  const auto directory = findRow(model, {}, QStringLiteral("navigation"));
  const auto file = findRow(model, directory, QStringLiteral("pivot.js"));
  const auto pivot = findRow(model, file, QStringLiteral("pivot"));
  tree.expand(directory);
  tree.expand(file);
  tree.scrollTo(pivot);
  tree.setCurrentIndex(pivot);
}

bool visibleGraph(QWidget &graph, const QString &target) {
  const auto &scroll = control<QScrollArea>(graph, "callGraphScroll");
  auto *page = scroll.widget();
  if (!page) {
    return false;
  }
  const auto &viewport = *scroll.viewport();
  const auto visible = [&](const QWidget &widget) {
    return widget.isVisible() &&
           QRect(widget.mapTo(&viewport, QPoint{}), widget.size()).intersects(viewport.rect());
  };
  auto *root = page->findChild<QFrame *>(QStringLiteral("callGraphRoot"));
  if (!root || !visible(*root)) {
    return false;
  }
  if (control<QLabel>(*root, "callGraphSymbol").text() != QStringLiteral("pivot") ||
      control<QLabel>(*page, "callGraphIncomingCount").text() != QStringLiteral("Incoming · 1") ||
      control<QLabel>(*page, "callGraphOutgoingCount").text() != QStringLiteral("Outgoing · 1")) {
    return false;
  }
  const auto sites = page->findChildren<QFrame *>(QStringLiteral("callGraphSite"));
  require(sites.size() == 2, "Expected one visible card per graph direction");
  bool inbound = false;
  bool outbound = false;
  for (auto *site : sites) {
    const auto &symbol = control<QLabel>(*site, "callGraphSymbol");
    const auto &link = control<QLabel>(*site, "callGraphCallSite");
    require(visible(*site) && symbol.isVisible() && link.isVisible() &&
                control<QLabel>(*site, "callGraphStatus").text() == QStringLiteral("Resolved"),
            "Expected visible resolved graph cards and source links");
    inbound |= symbol.text() == QStringLiteral("entry") &&
               link.accessibleName().contains(QStringLiteral("navigation/entry.js:2:"));
    outbound |= symbol.text() == target &&
                link.accessibleName().contains(QStringLiteral("navigation/pivot.js:3:"));
  }
  return inbound && outbound;
}

void waitForGraph(sq::gui::Window &window, QTreeView &tree, const QString &target) {
  auto &graph = control<QWidget>(window, "callGraph");
  waitFor([&] { return visibleGraph(graph, target); }, "Expected graph did not render");
  const auto selected = tree.currentIndex();
  require(selected.data().toString() == QStringLiteral("pivot") &&
              selected.parent().data().toString() == QStringLiteral("pivot.js") &&
              tree.selectionModel()->isSelected(selected) &&
              tree.visualRect(selected).intersects(tree.viewport()->rect()),
          "Pivot definition is not visibly selected");
  const auto &preview = control<QPlainTextEdit>(window, "repositorySource");
  require(preview.isVisible() && preview.textCursor().blockNumber() == 2 &&
              !preview.extraSelections().isEmpty() &&
              preview.toPlainText().contains(QStringLiteral("return %1(value);").arg(target)),
          "Source preview did not highlight the selected definition and show the expected call");
}

void verifyIndex(const TimedBackend &backend, int files) {
  const auto snapshot = backend.snapshot();
  require(bool(snapshot), "No query snapshot was published");
  auto reader = snapshot->reader();
  const auto result = reader->query(
      "SELECT (SELECT count(*) FROM files), (SELECT count(*) FROM functions), "
      "(SELECT count(*) FROM calls), (SELECT count(*) FROM arguments)");
  const auto &row = result.rows.at(0);
  require(std::get<std::int64_t>(row.at(0)) == files &&
              std::get<std::int64_t>(row.at(1)) == 2 * files &&
              std::get<std::int64_t>(row.at(2)) == files &&
              std::get<std::int64_t>(row.at(3)) == files,
          "Indexed file, function, call or argument count differs from fixture");
}

void runSession(const QDir &root, const QString &cache, int files, bool reopen) {
  auto owner = std::make_unique<TimedBackend>(cache);
  const auto &backend = *owner;
  sq::gui::Window window(std::move(owner));
  window.resize(1320, 840);
  window.show();
  auto &tabs = control<QTabWidget>(window, "workspaceTabs");
  tabs.setCurrentWidget(&control<QWidget>(window, "repositoryTab"));
  auto &reload = control<QPushButton>(window, "reloadWorkspace");
  auto &status = control<QLabel>(window, "statusMessage");
  auto &tree = control<QTreeView>(window, "repositoryTree");
  QApplication::processEvents();

  const auto waitForWorkspace = [&](const char *phase, Clock::time_point start) {
    waitFor([&] { return reload.isEnabled(); }, "Workspace did not finish indexing");
    const auto elapsed = Clock::now() - start;
    require(status.text() == QStringLiteral("Index ready"), status.text().toStdString());
    require(tree.isVisible() &&
                control<QComboBox>(window, "fileSelector").count() == files &&
                tree.model()->rowCount() == (files - navigationFiles + filesPerDirectory - 1) /
                                               filesPerDirectory + 1 &&
                control<QLabel>(window, "repositorySummary").text() ==
                    QStringLiteral("%1 files · %2 functions").arg(files).arg(2 * files) &&
                control<QLabel>(window, "repositoryCoverage").text() == QStringLiteral("No index warnings"),
            "Repository UI did not expose the expected files, functions and coverage");
    metric(phase, "backend_index", backend.indexTime());
    metric(phase, "workspace_ready", elapsed);
  };

  const auto phase = reopen ? "cached_reopen" : cache.isEmpty() ? "open" : "cache_populating_open";
  const auto startOpen = Clock::now();
  window.openWorkspace(root.absolutePath());
  waitForWorkspace(phase, startOpen);
  const auto startSelection = Clock::now();
  selectPivot(tree);
  waitForGraph(window, tree, reopen ? QStringLiteral("publish") : QStringLiteral("prepare"));
  metric(phase, "selection_to_graph", Clock::now() - startSelection);
  verifyIndex(backend, files);

  if (!reopen) {
    writePivot(root, "publish");
    const auto startReload = Clock::now();
    reload.click();
    waitForWorkspace("warm_reload", startReload);
    waitForGraph(window, tree, QStringLiteral("publish"));
    metric("warm_reload", "reload_to_graph", Clock::now() - startReload);
    verifyIndex(backend, files);
  }
}

} // namespace

int main(int argc, char **argv) {
  try {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
      qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QApplication app(argc, argv);
    QLocale::setDefault(QLocale::c());
    const auto args = app.arguments();
    bool valid = false;
    const auto files = args.size() >= 2 ? args[1].toInt(&valid) : 0;
    require(valid && files >= 3 && files <= 100'000 &&
                (args.size() == 2 || (args.size() == 3 && args[2] == QStringLiteral("--cache"))),
            "Usage: desktop_scale FILE_COUNT [--cache]  (3–100000 files)");

    const QTemporaryDir scratch;
    require(scratch.isValid(), "Could not create a temporary benchmark directory");
    const QDir directory(scratch.path());
    require(directory.mkdir(QStringLiteral("source")), "Could not create source root");
    const QDir root(directory.filePath(QStringLiteral("source")));
    const auto cache = args.size() == 3 ? directory.filePath(QStringLiteral("cache")) : QString{};
    std::cout << "files=" << files << " functions=" << 2 * files << " calls=" << files
              << " arguments=" << files << " qt=" << qVersion()
              << " platform=" << QApplication::platformName().toStdString()
              << "\nphase\tmilestone\telapsed_ms\tpeak_rss_mib\n"
              << std::fixed << std::setprecision(2);
    const auto start = Clock::now();
    generate(root, files);
    metric("fixture", "generate", Clock::now() - start);
    sq::gui::applyAppearance();
    runSession(root, cache, files, false);
    if (!cache.isEmpty()) {
      QDirIterator entries(cache, {QStringLiteral("*.sqcache")}, QDir::Files,
                           QDirIterator::Subdirectories);
      int records = 0;
      while (entries.hasNext()) {
        entries.next();
        ++records;
      }
      require(records == files, "Opt-in source cache did not publish a record for every file");
      runSession(root, cache, files, true);
    }
    std::cout << "verified process_peak_rss_mib=" << peakRssMiB() << '\n';
  } catch (const std::exception &error) {
    std::cerr << "Desktop scale benchmark failed: " << error.what() << '\n';
    return 1;
  }
}
