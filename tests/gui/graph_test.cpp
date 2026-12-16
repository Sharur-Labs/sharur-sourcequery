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
  explicit Snapshot(std::vector<sq::SourceFile> files) : engine_(std::move(files)) {}

  std::unique_ptr<sq::QueryEngine> reader() const override { return engine_.reader(); }

private:
  sq::QueryEngine engine_;
};

Location definition(const std::vector<sq::SourceFile> &files, const std::string &path,
                    const std::string &name) {
  for (const auto &file : files) {
    if (file.path != path) {
      continue;
    }
    for (const auto &function : file.functions) {
      if (function.name == name) {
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
      sq::parse_file("a.js", "export function target(x, y) { return x; }\n", "javascript"),
      sq::parse_file("b.js", "export function target(x, y) { return y; }\n", "javascript"),
      sq::parse_file("entry.js",
                     "import {target as first} from './a.js';\n"
                     "import {target as second} from './b.js';\n"
                     "function entry(x, y) {\n"
                     "  first(x, y);\n"
                     "  const note = 'é'; first(x, y);\n"
                     "  second(x, y);\n"
                     "  missing(x);\n"
                     "  noArgs();\n"
                     "  missing(x);\n  missing(x);\n  missing(x);\n  missing(x);\n  missing(x);\n"
                     "}\n",
                     "javascript"),
      sq::parse_file("overloads.cpp",
                     "void target(int x) {}\n"
                     "void target(double x) {}\n"
                     "void probe(int x) { target(x); }\n",
                     "cpp"),
  };
  const auto a = definition(files, "a.js", "target");
  const auto b = definition(files, "b.js", "target");
  const auto entry = definition(files, "entry.js", "entry");
  const auto probe = definition(files, "overloads.cpp", "probe");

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

  graph.selectFunction(entry);
  require(QTest::qWaitFor([&] { return countIs(graph, "Outgoing", "Outgoing · 10 (1–8)"); }, 5000),
          "Render the first bounded page of outgoing calls.");
  require(graph.findChildren<QFrame *>(QStringLiteral("callGraphSite")).size() == 8,
          "Only visible call sites should create widgets.");
  require(hasStatus(graph, "Resolved") && hasStatus(graph, "Unresolved") &&
              hasStatus(graph, "No argument evidence"),
          "Outgoing statuses should expose missing argument evidence separately.");
  auto &definitionLink =
      findLink(graph, "callGraphDefinition", QStringLiteral("b.js:%1:%2").arg(b.line).arg(b.column));
  QTest::mouseClick(&definitionLink, Qt::LeftButton, Qt::NoModifier, QPoint(10, 8));
  require(equal(selected, b), "Resolved definition opens its exact source location.");
  auto *next = graph.findChild<QPushButton *>(QStringLiteral("callGraphNext"));
  require(next != nullptr, "A further page is available.");
  next->click();
  require(QTest::qWaitFor([&] { return countIs(graph, "Outgoing", "Outgoing · 10 (9–10)"); }, 5000),
          "Remaining outgoing calls should be available on demand.");

  graph.selectFunction(a);
  graph.selectFunction(probe);
  require(QTest::qWaitFor([&] { return hasStatus(graph, "Ambiguous"); }, 5000),
          "Latest selection wins and distinguishes ambiguity from missing definitions.");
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
