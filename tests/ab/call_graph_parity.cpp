#include "backend.hpp"
#include "call_graph.hpp"
#include "sql.hpp"

#include <QApplication>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QScrollArea>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void write(const QTemporaryDir &root, const char *name, const QByteArray &content) {
  QFile file(root.filePath(QString::fromLatin1(name)));
  require(file.open(QIODevice::WriteOnly) && file.write(content) == content.size(), "Could not write fixture");
}

const sq::gui::Function &function(const sq::gui::Workspace &workspace, const QString &path,
                                  const QString &name, int line) {
  for (const auto &file : workspace.files) {
    if (file.path != path) continue;
    for (const auto &definition : file.functions) {
      if (definition.name == name && definition.location.line == line) return definition;
    }
  }
  throw std::runtime_error("Could not find indexed definition");
}

QString coord(const sq::gui::Location &location) {
  return QStringLiteral("%1:%2:%3").arg(location.path).arg(location.line).arg(location.column);
}

QString getText(QWidget &widget, const char *name) {
  auto *label = widget.findChild<QLabel *>(QString::fromLatin1(name));
  return label ? label->text() : QString{};
}

void graphReport(sq::gui::CallGraph &graph, const sq::gui::Function &function) {
  auto *scroll = graph.findChild<QScrollArea *>(QStringLiteral("callGraphScroll"));
  require(scroll != nullptr, "Missing call graph scroll area");
  graph.selectFunction(function.location);
  require(QTest::qWaitFor([&] {
    return scroll->widget() && scroll->widget()->findChild<QFrame *>(QStringLiteral("callGraphRoot"));
  }, 10000), "Call graph did not render");

  auto &page = *scroll->widget();
  const auto *root = page.findChild<QFrame *>(QStringLiteral("callGraphRoot"));
  require(root != nullptr && root->findChild<QLabel *>(QStringLiteral("callGraphSymbol"))->text() == function.name,
          "Wrong call graph selection");
  std::cout << "graph " << coord(function.location).toStdString() << " " << function.name.toStdString()
            << " | " << getText(page, "callGraphIncomingCount").toStdString()
            << " | " << getText(page, "callGraphOutgoingCount").toStdString() << '\n';
  for (auto *card : page.findChildren<QFrame *>(QStringLiteral("callGraphSite"))) {
    const auto symbol = getText(*card, "callGraphSymbol");
    const auto status = getText(*card, "callGraphStatus");
    auto *call = card->findChild<QLabel *>(QStringLiteral("callGraphCallSite"));
    auto *definition = card->findChild<QLabel *>(QStringLiteral("callGraphDefinition"));
    require(call != nullptr, "Call card lost its call site");
    sq::gui::Location selected;
    graph.onSelected = [&](const auto &location) { selected = location; };
    QTest::mouseClick(call, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
    const QString callSite = coord(selected);
    require(!selected.path.isEmpty() && call->toolTip().contains(callSite), "Call-site click lost coordinates");
    QString target = QStringLiteral("(none)");
    if (definition) {
      selected = {};
      QTest::mouseClick(definition, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
      target = coord(selected);
      require(!selected.path.isEmpty() && definition->toolTip().contains(target), "Definition click lost coordinates");
    }
    std::cout << "  " << symbol.toStdString() << " | " << status.toStdString() << " | "
              << callSite.toStdString() << " | " << target.toStdString() << '\n';
    graph.onSelected = {};
  }
}

void traceReport(sq::QueryEngine &engine, const char *query, const char *callee) {
  const auto result = engine.query(query);
  require(result.trace && result.rows.size() == 1 && result.trace_rows.size() == 1,
          "Unexpected parameter trace result size");
  const auto &row = result.rows.front();
  const auto value = [&](const char *name) -> const std::string & {
    const auto column = std::find(result.columns.begin(), result.columns.end(), name);
    require(column != result.columns.end(), name);
    return std::get<std::string>(row.at(static_cast<std::size_t>(column - result.columns.begin())));
  };
  require(value("target_function") == callee && value("status") == "terminal",
          "Existing parameter trace lost its resolved terminal");
  std::cout << "trace " << value("origin_function") << " -> " << value("target_function")
            << " | " << value("argument") << " | " << value("status") << " | "
            << value("breadcrumbs") << '\n';
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    QTemporaryDir root;
    require(root.isValid(), "Could not create fixture");
    write(root, "helper.js", "export function done() {}\nexport function pass(value) { return value; }\n");
    write(root, "entry.js", "import { done, pass } from './helper.js';\n"
                           "function begin(value) { done(); pass(value); missing(); }\n");
    write(root, "Worker.java", "class Worker {\n"
                              "  void begin(String value) { this.finish(); this.finish(value); }\n"
                              "  void finish() {}\n"
                              "  void finish(String value) {}\n"
                              "}\n"
                              "class Stranger { void finish() {} }\n");
    auto backend = sq::gui::makeBackend();
    auto workspace = backend->index(root.path());
    require(workspace.files.size() == 3 && workspace.warnings.isEmpty(), "Fixture did not index cleanly");
    auto snapshot = backend->snapshot();
    require(snapshot != nullptr, "Graph backend lost its snapshot");
    sq::gui::CallGraph graph;
    graph.resize(1200, 900);
    graph.show();
    graph.setSnapshot(snapshot);
    graphReport(graph, function(workspace, QStringLiteral("entry.js"), QStringLiteral("begin"), 2));
    graphReport(graph, function(workspace, QStringLiteral("helper.js"), QStringLiteral("done"), 1));
    graphReport(graph, function(workspace, QStringLiteral("helper.js"), QStringLiteral("pass"), 2));
    graphReport(graph, function(workspace, QStringLiteral("Worker.java"), QStringLiteral("begin"), 2));
    graphReport(graph, function(workspace, QStringLiteral("Worker.java"), QStringLiteral("finish"), 3));
    graphReport(graph, function(workspace, QStringLiteral("Worker.java"), QStringLiteral("finish"), 4));
    graphReport(graph, function(workspace, QStringLiteral("Worker.java"), QStringLiteral("finish"), 6));
    auto reader = snapshot->reader();
    traceReport(*reader, "TRACE PARAMETER 'value' IN 'begin' FILE 'entry.js'", "pass");
    traceReport(*reader, "TRACE PARAMETER 'value' IN 'begin' FILE 'Worker.java'", "finish");
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
