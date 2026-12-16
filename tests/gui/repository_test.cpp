#include "repository_explorer.hpp"

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QLabel>
#include <QLocale>
#include <QTest>
#include <QTreeView>

#include <iostream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {

using sq::gui::File;
using sq::gui::Location;
using sq::gui::RepositoryExplorer;
using sq::gui::Workspace;

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Widget> Widget &control(RepositoryExplorer &explorer, const char *name) {
  auto *widget = explorer.findChild<Widget *>(QString::fromLatin1(name));
  require(widget != nullptr, name);
  return *widget;
}

bool matches(const Location &left, const Location &right) {
  return left.path == right.path && left.line == right.line && left.column == right.column;
}

void click(QTreeView &tree, const QModelIndex &index) {
  tree.scrollTo(index);
  const auto rect = tree.visualRect(index);
  require(rect.isValid() && !rect.isEmpty(), "Repository row is not visible");
  QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, rect.center());
}

Workspace fixture() {
  Workspace workspace;
  workspace.root = QStringLiteral("/projects/repository");
  workspace.warnings = QStringLiteral("Some source could not be read.");
  workspace.coverage = {3, 1, 2};
  const QString nested = QStringLiteral("src/lib/overloads.cpp");
  const QString sibling = QStringLiteral("src/overloads.cpp");
  workspace.files = {
      {sibling, QStringLiteral("cpp"), {{QStringLiteral("run"), {sibling, 8, 3}, {}}}, {}},
      {QStringLiteral("main.cpp"), QStringLiteral("cpp"), {}, {}},
      {nested, QStringLiteral("cpp"),
       {{QStringLiteral("run"), {nested, 8, 3}, {}}, {QStringLiteral("run"), {nested, 8, 20}, {}}},
       {}},
  };
  return workspace;
}

void verifyExplorer() {
  RepositoryExplorer explorer;
  explorer.resize(430, 460);
  explorer.show();
  auto &tree = control<QTreeView>(explorer, "repositoryTree");
  auto &empty = control<QLabel>(explorer, "repositoryEmpty");
  auto &coverage = control<QLabel>(explorer, "repositoryCoverage");
  auto &summary = control<QLabel>(explorer, "repositorySummary");
  auto &root = control<QLabel>(explorer, "repositoryRoot");
  auto &model = *tree.model();
  QAbstractItemModelTester modelCheck(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
  require(empty.isVisible() && !tree.isVisible() && !coverage.isVisible(),
          "An unopened repository should show the folder prompt");

  // The explorer owns everything it needs after this temporary workspace is destroyed.
  explorer.setWorkspace(fixture());
  QApplication::processEvents();
  require(tree.isVisible() && !empty.isVisible(), "Populated tree did not replace the empty state");
  require(root.text() == QStringLiteral("repository"), "Repository label did not show the root name");
  require(summary.text() == QStringLiteral("3 files · 3 functions"), "Repository counts are incorrect");
  require(coverage.text().contains(QStringLiteral("1 file with parse errors")) &&
              coverage.text().contains(QStringLiteral("2 discovery warnings")),
          "Coverage did not show both sources of incomplete indexing");
  require(coverage.toolTip().contains(QStringLiteral("Some source could not be read.")),
          "Coverage did not retain the workspace warning");

  const auto src = model.index(0, 0);
  const auto main = model.index(1, 0);
  const auto lib = model.index(0, 0, src);
  const auto nested = model.index(0, 0, lib);
  const auto sibling = model.index(1, 0, src);
  require(model.rowCount() == 2 && model.data(src).toString() == QStringLiteral("src") &&
              model.data(main).toString() == QStringLiteral("main.cpp"),
          "Root directory and file rows are incorrect");
  require(model.data(model.index(0, 1)).toString() == QStringLiteral("2 files · 3 functions") &&
              model.data(model.index(0, 1, lib)).toString() == QStringLiteral("2 functions"),
          "Directory and file aggregate counts are incorrect");
  require(model.rowCount(main) == 0 && !tree.isExpanded(src) && !tree.isExpanded(lib) &&
              !tree.isExpanded(nested),
          "Directories and files should start collapsed");

  std::vector<Location> emitted;
  explorer.onSelected = [&](const Location &location) { emitted.push_back(location); };
  click(tree, src);
  require(emitted.empty() && explorer.selectedLocation().path.isEmpty(),
          "A directory click produced a source location");
  click(tree, main);
  require(emitted.size() == 1 && matches(emitted.back(), {QStringLiteral("main.cpp"), 0, 0}),
          "A source file without functions did not produce its path");

  const Location first{QStringLiteral("src/lib/overloads.cpp"), 8, 3};
  const Location second{first.path, 8, 20};
  require(explorer.selectLocation(second), "Could not reveal the second overload");
  require(tree.isExpanded(src) && tree.isExpanded(lib) && tree.isExpanded(nested),
          "Selecting a declaration did not reveal all ancestors");
  require(matches(explorer.selectedLocation(), second) && emitted.size() == 1,
          "Silent selection did not restore the exact definition");
  require(!explorer.selectLocation({second.path, 8, 99}) &&
              matches(explorer.selectedLocation(), second),
          "Unavailable coordinates incorrectly selected an overload");

  const auto firstRow = model.index(0, 0, nested);
  const auto secondRow = model.index(1, 0, nested);
  require(model.data(firstRow) == model.data(secondRow) &&
              model.data(model.index(0, 1, nested)) != model.data(model.index(1, 1, nested)),
          "Same-line overloads could not be distinguished in the browser");
  click(tree, firstRow);
  require(emitted.size() == 2 && matches(emitted.back(), first),
          "Clicking the first overload did not emit its column");
  QTest::keyClick(&tree, Qt::Key_Down);
  require(emitted.size() == 3 && matches(emitted.back(), second),
          "Keyboard navigation did not distinguish the same-line overloads");

  const Location siblingLocation{QStringLiteral("src/overloads.cpp"), 8, 3};
  require(explorer.selectLocation(siblingLocation, true) && emitted.size() == 4 &&
              matches(emitted.back(), siblingLocation) && tree.currentIndex().parent() == sibling,
          "Navigation did not distinguish the same definition name across files");

  auto replacement = fixture();
  replacement.files.pop_back();
  replacement.coverage = {2, 0, 0};
  replacement.warnings.clear();
  explorer.setWorkspace(replacement);
  require(!explorer.selectLocation(second) && explorer.selectedLocation().path.isEmpty(),
          "Refresh left a stale definition selected");
  require(emitted.size() == 4 && coverage.text() == QStringLiteral("No index warnings"),
          "Refresh navigated unexpectedly or kept a stale coverage warning");
  require(explorer.selectLocation(siblingLocation) && emitted.size() == 4,
          "A surviving definition could not be silently restored after refresh");

  replacement.files.clear();
  replacement.coverage = {0, 0, 1};
  explorer.setWorkspace(replacement);
  require(empty.isVisible() && !tree.isVisible() &&
              coverage.text().contains(QStringLiteral("1 discovery warning")),
          "An empty index hid its coverage warning");
}

void verifyLargeBranch() {
  RepositoryExplorer explorer;
  Workspace workspace;
  workspace.root = QStringLiteral("/projects/large");
  const QString path = QStringLiteral("wide/file.cpp");
  File file{path, QStringLiteral("cpp"), {}, {}};
  constexpr int declarations = 12000;
  for (int line = 1; line <= declarations; ++line) {
    file.functions.push_back({QStringLiteral("overload"), {path, line, 1}, {}});
  }
  workspace.files.push_back(std::move(file));
  workspace.coverage = {1, 0, 0};
  explorer.setWorkspace(workspace);
  auto &tree = control<QTreeView>(explorer, "repositoryTree");
  require(tree.model()->rowCount() == 1 && !tree.isExpanded(tree.model()->index(0, 0)),
          "A large branch was expanded during indexing");
  const Location end{path, declarations, 1};
  require(explorer.selectLocation(end) && matches(explorer.selectedLocation(), end),
          "Could not select the last declaration in a large file");
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QLocale::setDefault(QLocale::c());
  try {
    verifyExplorer();
    verifyLargeBranch();
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
