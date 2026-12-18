#include "call_graph.hpp"
#include "../../native/parser.hpp"

#include <QApplication>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QTest>

#include <algorithm>
#include <stdexcept>

namespace {

using sq::gui::CallGraph;
using sq::gui::Location;

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

class Snapshot final : public sq::gui::QuerySnapshot {
public:
  explicit Snapshot(std::vector<sq::SourceFile> files)
      : engine_(std::move(files), {}, sq::CallGraphIndex::enabled) {}

  std::unique_ptr<sq::QueryEngine> reader() const override { return engine_.reader(); }

private:
  sq::QueryEngine engine_;
};

Location definition(const std::vector<sq::SourceFile> &files, const std::string &path,
                    const std::string &name, int line = 0) {
  for (const auto &file : files) {
    if (file.path != path) {
      continue;
    }
    for (const auto &function : file.functions) {
      if (function.name == name && (line == 0 || function.line == line)) {
        return {QString::fromStdString(path), function.line, function.column};
      }
    }
  }
  throw std::runtime_error("Fixture definition is missing.");
}

bool equal(const Location &lhs, const Location &rhs) {
  return lhs.path == rhs.path && lhs.line == rhs.line && lhs.column == rhs.column;
}

QLabel &findLink(CallGraph &graph, const char *type, const QString &coordinate) {
  for (auto *label : graph.findChildren<QLabel *>(QString::fromLatin1(type))) {
    if (label->text().contains(coordinate)) {
      return *label;
    }
  }
  throw std::runtime_error("Source link is missing.");
}

bool hasStatus(CallGraph &graph, const QString &status) {
  const auto labels = graph.findChildren<QLabel *>(QStringLiteral("callGraphStatus"));
  return std::any_of(labels.cbegin(), labels.cend(),
                     [&](const QLabel *label) { return label->text() == status; });
}

bool countIs(CallGraph &graph, const QString &direction, const QString &text) {
  const auto *count =
      graph.findChild<QLabel *>(QStringLiteral("callGraph%1Count").arg(direction));
  return count && count->text() == text;
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  std::vector<sq::SourceFile> files{
      sq::parse_file("a.js",
                     "export function target(x, y) { return x; }\n"
                     "export function noArgs() {}\n",
                     "javascript"),
      sq::parse_file("b.js", "export function target(x, y) { return y; }\n", "javascript"),
      sq::parse_file("entry.js",
                     "import {target as first, noArgs} from './a.js';\n"
                     "import {target as second} from './b.js';\n"
                     "function entry(x, y) {\n"
                     "  first(x, y);\n"
                     "  const note = 'é'; first(x, y);\n"
                     "  second(x, y);\n"
                     "  missing(x);\n"
                     "  noArgs(); noArgs(1);\n"
                     "  missing(x);\n  missing(x);\n  missing(x);\n  missing(x);\n"
                     "}\n",
                     "javascript"),
      sq::parse_file("repeat.js",
                     "import {noArgs} from './a.js';\n"
                     "function repeat() {\n"
                     "  noArgs(); noArgs(); noArgs(); noArgs();\n"
                     "  noArgs(); noArgs(); noArgs(); noArgs();\n"
                     "}\n",
                     "javascript"),
      sq::parse_file("overloads.cpp",
                     "void target() {}\n"
                     "void target(double x = 0) {}\n"
                     "void probe() { target(); }\n",
                     "cpp"),
      sq::parse_file("Worker.java",
                     "class Worker {\n"
                     "  void start() { this.ping(); this.ping(\"tag\"); this.missing(); }\n"
                     "  void ping() {}\n"
                     "  void ping(String tag) {}\n"
                     "}\n"
                     "class Other { void ping() {} }\n",
                     "java"),
  };
  const auto a = definition(files, "a.js", "target");
  const auto b = definition(files, "b.js", "target");
  const auto noArgs = definition(files, "a.js", "noArgs");
  const auto entry = definition(files, "entry.js", "entry");
  const auto probe = definition(files, "overloads.cpp", "probe");
  const auto start = definition(files, "Worker.java", "start");
  const auto ping = definition(files, "Worker.java", "ping", 3);
  const auto taggedPing = definition(files, "Worker.java", "ping", 4);
  const auto otherPing = definition(files, "Worker.java", "ping", 6);

  CallGraph graph;
  graph.resize(780, 640);
  graph.show();
  graph.setSnapshot(std::make_shared<Snapshot>(std::move(files)));
  require(graph.findChild<QLabel *>(QStringLiteral("callGraphMessage")) != nullptr,
          "Opening a snapshot should await a selection.");
  graph.selectFunction(a);
  require(QTest::qWaitFor([&] { return countIs(graph, "Incoming", "Incoming · 2"); }, 5000),
          "Two caller sites should remain two even when each maps multiple arguments.");
  require(countIs(graph, "Outgoing", "Outgoing · 0"), "Leaf has no outgoing calls.");
  Location selected;
  graph.onSelected = [&](const Location &location) { selected = location; };
  auto &incomingLink = findLink(graph, "callGraphCallSite", QStringLiteral("entry.js:5:22"));
  QTest::mouseClick(&incomingLink, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
  require(equal(selected, {QStringLiteral("entry.js"), 5, 22}),
          "Call-site activation must preserve its UTF-8 byte column.");

  graph.selectFunction(b);
  require(QTest::qWaitFor([&] { return countIs(graph, "Incoming", "Incoming · 1"); }, 5000),
          "Same-named function in another file has its own caller.");

  graph.selectFunction(noArgs);
  require(QTest::qWaitFor([&] { return countIs(graph, "Incoming", "Incoming · 10 (1–8)"); }, 5000),
          "Calls without mapped arguments should appear on the incoming page.");
  auto &emptyCall = findLink(graph, "callGraphCallSite", QStringLiteral("entry.js:8:3"));
  QTest::mouseClick(&emptyCall, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
  require(equal(selected, {QStringLiteral("entry.js"), 8, 3}),
          "A zero-argument caller opens its exact call site.");
  auto &unmappedCall = findLink(graph, "callGraphCallSite", QStringLiteral("entry.js:8:13"));
  QTest::mouseClick(&unmappedCall, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
  require(equal(selected, {QStringLiteral("entry.js"), 8, 13}),
          "A caller with an unmapped argument remains a distinct site on the same line.");
  auto *next = graph.findChild<QPushButton *>(QStringLiteral("callGraphNext"));
  require(next != nullptr, "A further incoming page is available.");
  next->click();
  require(QTest::qWaitFor([&] { return countIs(graph, "Incoming", "Incoming · 10 (9–10)"); }, 5000),
          "A later page retains the remaining zero-argument sites.");

  graph.selectFunction(entry);
  require(QTest::qWaitFor([&] { return countIs(graph, "Outgoing", "Outgoing · 10 (1–8)"); }, 5000),
          "Render the first bounded page of outgoing calls.");
  require(graph.findChildren<QFrame *>(QStringLiteral("callGraphSite")).size() == 8,
          "Only visible call sites should create widgets.");
  require(hasStatus(graph, "Resolved") && hasStatus(graph, "Unresolved"),
          "Outgoing statuses distinguish static targets from missing definitions.");
  auto &emptyTarget = findLink(graph, "callGraphDefinition",
                               QStringLiteral("a.js:%1:%2").arg(noArgs.line).arg(noArgs.column));
  QTest::mouseClick(&emptyTarget, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
  require(equal(selected, noArgs), "A call without mapped arguments opens the resolved target.");
  auto &definitionLink =
      findLink(graph, "callGraphDefinition", QStringLiteral("b.js:%1:%2").arg(b.line).arg(b.column));
  QTest::mouseClick(&definitionLink, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
  require(equal(selected, b), "Resolved definition opens its exact source location.");
  next = graph.findChild<QPushButton *>(QStringLiteral("callGraphNext"));
  require(next != nullptr, "A further page is available.");
  next->click();
  require(QTest::qWaitFor([&] { return countIs(graph, "Outgoing", "Outgoing · 10 (9–10)"); }, 5000),
          "Remaining outgoing calls should be available on demand.");

  graph.selectFunction(start);
  require(QTest::qWaitFor([&] { return countIs(graph, "Outgoing", "Outgoing · 3"); }, 5000),
          "Java method calls should appear in the outgoing graph.");
  auto &javaTarget = findLink(graph, "callGraphDefinition",
                              QStringLiteral("Worker.java:%1:%2").arg(ping.line).arg(ping.column));
  QTest::mouseClick(&javaTarget, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
  require(equal(selected, ping), "A no-argument Java call selects the correct overload.");
  require(hasStatus(graph, "Unresolved"), "A missing no-argument Java method stays unresolved.");
  graph.selectFunction(ping);
  require(QTest::qWaitFor([&] { return countIs(graph, "Incoming", "Incoming · 1"); }, 5000),
          "The no-argument Java overload receives its own caller.");
  graph.selectFunction(taggedPing);
  require(QTest::qWaitFor([&] { return countIs(graph, "Incoming", "Incoming · 1"); }, 5000),
          "The Java overload with a parameter receives its own caller.");
  graph.selectFunction(otherPing);
  require(QTest::qWaitFor([&] { return countIs(graph, "Incoming", "Incoming · 0"); }, 5000),
          "A same-named method in another class receives no inferred callers.");

  graph.selectFunction(a);
  graph.selectFunction(probe);
  require(QTest::qWaitFor([&] { return hasStatus(graph, "Ambiguous"); }, 5000),
          "Latest selection wins and retains ambiguity for a no-argument C++ call.");
  require(graph.findChildren<QLabel *>(QStringLiteral("callGraphDefinition")).size() == 1,
          "An ambiguous edge does not link to either candidate.");

  graph.setSnapshot(std::make_shared<Snapshot>(std::vector<sq::SourceFile>{
      sq::parse_file("overloads.cpp", "void replacement() {}\n", "cpp"),
  }));
  require(QTest::qWaitFor([&] {
            const auto *notice = graph.findChild<QLabel *>(QStringLiteral("callGraphMessage"));
            return notice && notice->text().contains(QStringLiteral("unavailable"));
          }, 5000),
          "A stale definition must not be used against a replacement snapshot.");
  return 0;
}
