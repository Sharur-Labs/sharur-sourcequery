#include "window.hpp"

#include <QApplication>
#include <QComboBox>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QLabel>
#include <QPersistentModelIndex>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableView>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTest>
#include <QTreeView>

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

template <typename T> T &control(sq::gui::Window &window, const char *name) {
  auto *child = window.findChild<T *>(QString::fromLatin1(name));
  require(child != nullptr, name);
  return *child;
}

struct Memory {
  long resident = -1;
  long peak = -1;
};

Memory readMemory() {
  std::ifstream status("/proc/self/status");
  Memory memory;
  for (std::string line; std::getline(status, line);) {
    if (line.rfind("VmRSS:", 0) == 0) memory.resident = std::stol(line.substr(6));
    if (line.rfind("VmHWM:", 0) == 0) memory.peak = std::stol(line.substr(6));
  }
  require(memory.resident >= 0 && memory.peak >= 0, "Could not read Linux RSS");
  return memory;
}

QByteArray fixture(int functions) {
  QByteArray code;
  for (int index = 0; index < functions; ++index) {
    const auto name = QByteArray::number(index).rightJustified(2, '0');
    const auto next = QByteArray::number(index + 1).rightJustified(2, '0');
    code += "function hop" + name + "(value) {\n";
    if (index + 1 == functions) {
      code += "  return value;\n";
    } else {
      code += "  hop" + next + "(value);\n  hop" + next + "(value);\n";
    }
    code += "}\n";
  }
  return code;
}

// Visit the full model only after recording RSS. Display roles check the
// user-visible contents without deliberately realizing every tooltip.
int hashTree(const QAbstractItemModel &model, const QModelIndex &parent, QCryptographicHash &hash) {
  const auto children = model.rowCount(parent);
  const auto columns = model.columnCount(parent);
  hash.addData(QByteArray::number(children) + '\n');
  int nodes = children;
  for (int row = 0; row < children; ++row) {
    for (int column = 0; column < columns; ++column) {
      const auto value = model.index(row, column, parent).data().toString().toUtf8();
      hash.addData(QByteArray::number(value.size()) + ':' + value);
    }
    nodes += hashTree(model, model.index(row, 0, parent), hash);
  }
  return nodes;
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    require(argc == 3, "Usage: trace_memory explorer|query|history FUNCTION_COUNT");
    const std::string mode(argv[1]);
    require(mode == "explorer" || mode == "query" || mode == "history",
            "Expected explorer, query or history");
    const int functions = std::stoi(argv[2]);
    require(functions >= 2 && functions <= 17, "Use 2 to 17 functions");
    const bool query = mode != "explorer";
    QTemporaryDir directory;
    require(directory.isValid(), "Could not create fixture directory");
    QFile file(directory.filePath(QStringLiteral("branch.js")));
    const auto code = fixture(functions);
    require(file.open(QIODevice::WriteOnly) && file.write(code) == code.size(), "Could not write fixture");
    file.close();

    sq::gui::applyAppearance();
    sq::gui::Window window(sq::gui::makeBackend());
    window.resize(1440, 900);
    window.show();
    window.openWorkspace(directory.path());
    auto &traceRun = control<QPushButton>(window, "runTrace");
    require(QTest::qWaitFor([&] { return traceRun.isEnabled(); }, 30000), "Index did not finish");
    auto &function = control<QComboBox>(window, "functionSelector");
    require(function.count() == functions, "Index returned the wrong function count");
    require(function.currentText().startsWith(QStringLiteral("hop00")), "Wrong selected origin");
    if (query) {
      control<QTabWidget>(window, "workspaceTabs").setCurrentWidget(&control<QWidget>(window, "queryWorkspace"));
      control<QPlainTextEdit>(window, "queryEditor").setPlainText(
          QStringLiteral("TRACE PARAMETER 'value' IN 'hop00' FILE 'branch.js';"));
    }

    auto &run = query ? control<QPushButton>(window, "runQuery") : traceRun;
    auto &tree = control<QTreeView>(window, query ? "queryTree" : "callTree");
    auto &source = control<QLabel>(window, query ? "querySourceLocation" : "sourceLocation");
    QTest::qWait(100);
    const auto indexed = readMemory();
    require(run.isEnabled(), "Run is disabled before starting");
    QElapsedTimer timer;
    timer.start();
    QTest::mouseClick(&run, Qt::LeftButton);
    require(QTest::qWaitFor([&] { return run.isEnabled() && tree.isVisible(); }, 120000),
            "Trace did not become visible");
    const auto renderMs = timer.elapsed();
    QTest::qWait(100);
    const auto rendered = readMemory();

    const auto &model = *tree.model();
    require(model.rowCount() == 1, "Expected one trace origin");
    const auto root = model.index(0, 0);
    require(root.data().toString() == QStringLiteral("hop00(value)"), "Wrong visible origin");
    require(source.text() == QStringLiteral("branch.js:1:16"), "Wrong origin preview");
    auto branch = root;
    auto leaf = root;
    int nestedRows = 0;
    for (int depth = 1; depth < functions; ++depth) {
      require(model.rowCount(branch) == 2, "Branch does not contain two calls");
      tree.expand(branch);
      leaf = model.index(0, 0, branch);
      branch = leaf;
      ++nestedRows;
    }
    require(model.rowCount(leaf) == 0, "Unexpected last-function outgoing call");
    tree.scrollTo(leaf);
    const auto leafRect = tree.visualRect(leaf);
    require(leafRect.isValid(), "Leaf is not visible");
    QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, leafRect.center());
    require(tree.currentIndex() == leaf, "Mouse did not select the leaf");
    const auto location = QStringLiteral("branch.js:%1:3").arg(4 * (functions - 2) + 2);
    require(source.text() == location, "Wrong leaf preview");
    const auto tooltip = leaf.data(Qt::ToolTipRole).toString();
    require(tooltip.contains(QStringLiteral("value")), "Tooltip omitted argument evidence");
    if (!query) {
      const auto &details = control<QTextBrowser>(window, "inspectDetails");
      require(details.toPlainText().contains(QStringLiteral("branch.js:2:3")), "Inspector omitted the start of the route");
    }
    QTest::qWait(100);
    const auto selected = readMemory();

    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto count = hashTree(model, {}, hash);
    require(count == (1 << functions) - 1, "Trace tree has an unexpected total node count");
    const auto digest = hash.result().toHex();
    std::cout << "mode=" << mode << " functions=" << functions << " hops=" << count - 1
              << " render_ms=" << renderMs << " indexed_rss_kib=" << indexed.resident
              << " rendered_rss_kib=" << rendered.resident << " rendered_peak_kib=" << rendered.peak
              << " selected_rss_kib=" << selected.resident << " selected_peak_kib=" << selected.peak
              << " selected_depth=" << nestedRows << " tree_sha256=" << digest.constData()
              << '\n';
    if (mode == "history") {
      auto &history = control<QTreeView>(window, "queryHistory");
      const QPersistentModelIndex previous(history.currentIndex());
      require(previous.parent().isValid(), "The original statement is unavailable in history");
      control<QPlainTextEdit>(window, "queryEditor").setPlainText(QStringLiteral("SELECT 1;"));
      QTest::mouseClick(&run, Qt::LeftButton);
      auto &table = control<QTableView>(window, "queryResults");
      require(QTest::qWaitFor([&] { return table.isVisible() && table.model()->rowCount() == 1; }, 10000),
              "Replacement query did not finish");
      QTest::qWait(100);
      const auto switched = readMemory();
      history.scrollTo(previous);
      const auto restoreRect = history.visualRect(previous);
      require(restoreRect.isValid(), "The original statement is not visible in history");
      timer.restart();
      QTest::mouseClick(history.viewport(), Qt::LeftButton, Qt::NoModifier, restoreRect.center());
      require(QTest::qWaitFor([&] { return tree.isVisible(); }, 120000), "History did not restore the trace");
      const auto restoreMs = timer.elapsed();
      QTest::qWait(100);
      const auto restored = readMemory();
      QCryptographicHash restoredHash(QCryptographicHash::Sha256);
      require(hashTree(*tree.model(), {}, restoredHash) == count && restoredHash.result().toHex() == digest,
              "History restore changed the tree");
      require(source.text() == QStringLiteral("branch.js:1:16"), "History restored the wrong source");
      std::cout << "restored_ms=" << restoreMs << " switched_rss_kib=" << switched.resident
                << " restored_rss_kib=" << restored.resident << " restored_peak_kib=" << restored.peak
                << " restored_tree_sha256=" << digest.constData() << '\n';
    }
  } catch (const std::exception &ex) {
    std::cerr << ex.what() << '\n';
    return 1;
  }
}
