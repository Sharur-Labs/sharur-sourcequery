#include "window.hpp"
#include "map_canvas.hpp"

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QClipboard>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QTreeView>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableView>
#include <QTimer>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBrowser>
#include <QTreeView>
#include <QTreeWidget>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <typename Predicate> void waitFor(Predicate predicate, const char *message) {
  require(QTest::qWaitFor(predicate, 5000), message);
}

template <typename Widget> Widget &control(sq::gui::Window &window, const char *name) {
  auto *widget = window.findChild<Widget *>(QString::fromLatin1(name));
  require(widget != nullptr, name);
  return *widget;
}

void write(const QDir &root, const char *path, const QByteArray &content) {
  QFile file(root.filePath(QString::fromUtf8(path)));
  require(file.open(QIODevice::WriteOnly), path);
  require(file.write(content) == content.size(), path);
}

void selectIndex(QComboBox &box, int index) {
  require(index >= 0, "Selector entry is missing");
  box.setFocus();
  QTest::keyClick(&box, Qt::Key_Home);
  for (int step = 0; step < index; ++step) {
    QTest::keyClick(&box, Qt::Key_Down);
  }
  require(box.currentIndex() == index, "Keyboard did not select the requested entry");
}

void select(QComboBox &box, const QString &text) {
  selectIndex(box, box.findText(text, Qt::MatchStartsWith));
}

void chooseNode(QTreeView &tree, const QModelIndex &item) {
  tree.scrollTo(item);
  const auto region = tree.visualRect(item);
  require(region.isValid() && !region.isEmpty(), "Tree item is not visible");
  QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, region.center());
  require(tree.currentIndex().siblingAtColumn(0) == item, "The selected trace node did not change");
}

QModelIndex child(const QModelIndex &parent, int row) {
  return parent.model()->index(row, 0, parent);
}

int childCount(const QModelIndex &parent) {
  return parent.model()->rowCount(parent);
}

QString text(const QModelIndex &index, int column = 0) {
  return index.siblingAtColumn(column).data().toString();
}

void buildFixture(const QDir &root) {
  require(root.mkpath(QStringLiteral("catalog")), "Fixture directory");
  write(root, "catalog/card.py",
        "from renderer import render\nfrom archive import store\n\n"
        "def browse(label, spare):\n"
        "    title = label\n    render(title)\n    store(label)\n\n"
        "def no_parameters():\n    pass\n");
  write(root, "renderer.py",
        "from preview import present\n\ndef render(title):\n"
        "    caption = title\n    present(caption)\n");
  write(root, "preview.py",
        "from renderer import render\n\ndef present(value):\n    render(value)\n");
  write(root, "archive.py", "def store(text):\n    write(text)\n");
  write(root, "navigation.sq",
        "RULE 'preview handoff' WHEN BUILTIN = 'TRACE' AND HOP = 2 AND CALLEE = 'present' "
        "EMIT 'Review the preview handoff';\n");
  write(root, "draft.go", "package guide\nfunc draft(\n");
  write(root, "a.py", "def available(name):\n    print(name)\n");
  write(root, "é.py", "def témoin(prénom):\n    é = prénom; note(é)\n");
  write(root, "twins.js", "class A { greet(x) { draw(x); } } class B { greet(x) { color(x); } }\n");
}

void verifyClassic(const QString &binary, const QString &path) {
  QProcess command;
  command.start(binary,
                {path, QStringLiteral("--format"), QStringLiteral("classic"), QStringLiteral("-q"),
                 QStringLiteral("TRACE PARAMETER 'label' IN 'browse' "
                                "FILE 'catalog/card.py'")});
  require(command.waitForFinished(5000), "Classic CLI trace did not finish");
  require(command.exitStatus() == QProcess::NormalExit && command.exitCode() == 0,
          "Classic CLI trace failed");
  const auto output = command.readAllStandardOutput();
  require(output.count("Hop ") == 5 && output.count("Origin  catalog/card.py:4") == 5,
          "Unexpected classic CLI edge or origin count");
  for (const auto *field :
       {"[cycle]", "[unresolved]", "Via  title", "Via  caption", "renderer.py:5:5"}) {
    require(output.contains(field), field);
  }
  std::cout << "A: classic CLI returned five edges and five repeated origins.\n";
}

void verifyLayout(sq::gui::Window &window, const QSize &size, const QString &images) {
  window.resize(size);
  QTest::qWait(20);
  require(window.size() == size, "Window clamped the requested layout size");
  for (auto *name : {"traceControls", "callTree", "inspectorPanel", "sourcePreview", "statusBar"}) {
    auto &widget = control<QWidget>(window, name);
    const auto withinWindow = QRect(widget.mapTo(&window, QPoint{}), widget.size());
    require(widget.isVisibleTo(&window) && window.rect().contains(withinWindow) &&
                widget.width() > 0 && widget.height() > 0,
            name);
  }
  if (!images.isEmpty()) {
    const auto filename =
        QStringLiteral("sourcequery-%1x%2.png").arg(size.width()).arg(size.height());
    require(window.grab().save(QDir(images).filePath(filename)), "Could not save widget snapshot");
  }
}

void verifyWidgets(const QString &root, const QString &images) {
  sq::gui::Window window(sq::gui::makeBackend());
  window.show();
  window.activateWindow();
  auto &file = control<QComboBox>(window, "fileSelector");
  auto &function = control<QComboBox>(window, "functionSelector");
  auto &parameter = control<QComboBox>(window, "parameterSelector");
  auto &run = control<QPushButton>(window, "runTrace");
  auto &open = control<QPushButton>(window, "openFolder");
  auto &tree = control<QTreeView>(window, "callTree");
  auto &status = control<QLabel>(window, "statusMessage");
  auto &details = control<QTextBrowser>(window, "inspectDetails");
  auto &source = control<QPlainTextEdit>(window, "sourcePreview");
  auto &location = control<QLabel>(window, "sourceLocation");
  require(!run.isEnabled() && open.isEnabled() && !tree.isVisible(), "Unexpected empty state");

  window.openWorkspace(QDir(root).filePath(QStringLiteral("unavailable")));
  require(!open.isEnabled(), "Indexing did not disable opening another workspace");
  waitFor([&] { return open.isEnabled(); }, "Invalid folder did not recover");
  require(!run.isEnabled() &&
              status.text().contains(QStringLiteral("existing"), Qt::CaseInsensitive),
          "Invalid folder lacked an actionable diagnostic");
  window.openWorkspace(root);
  waitFor([&] { return open.isEnabled() && file.count() == 8; }, "Workspace was not indexed");
  require(control<QPushButton>(window, "indexWarnings").isVisible(), "Parse warning did not show");
  require(!window.findChild<QSpinBox *>(QStringLiteral("depthSelector")), "TRACE exposed a depth control");
  select(file, QStringLiteral("catalog/card.py"));
  select(function, QStringLiteral("no_parameters"));
  require(!run.isEnabled() && parameter.count() == 0, "Parameterless function left trace enabled");
  select(function, QStringLiteral("browse"));
  select(parameter, QStringLiteral("label"));

  QTest::mouseClick(&run, Qt::LeftButton);
  require(!run.isEnabled() && !file.isEnabled(), "Tracing did not disable input");
  waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Trace tree did not render");
  require(tree.model()->rowCount() == 1, "Trace tree did not group by origin");
  auto origin = tree.model()->index(0, 0);
  require(text(origin, 0) == QStringLiteral("browse(label)") && childCount(origin) == 2,
          "Origin or branch count differs");
  auto render = child(origin, 0);
  auto store = child(origin, 1);
  require(text(render, 0) == QStringLiteral("render(title)") && childCount(render) == 1,
          "Render branch is missing");
  require(text(store, 0) == QStringLiteral("store(text)") && childCount(store) == 1,
          "Store branch is missing");
  auto present = child(render, 0);
  require(text(present, 0) == QStringLiteral("present(value)") && childCount(present) == 1,
          "Second hop is missing");
  require(text(child(present, 0), 2) == QStringLiteral("Cycle") &&
              childCount(child(present, 0)) == 0 &&
              text(child(store, 0), 2) == QStringLiteral("Unresolved") &&
              childCount(child(store, 0)) == 0,
          "Stopped routes should appear as distinct leaves");
  require(render.data(Qt::ToolTipRole).toString().contains(QStringLiteral("argument 1: title")),
          "Argument evidence is missing");

  auto &expand = control<QPushButton>(window, "expandTree");
  auto &collapse = control<QPushButton>(window, "collapseTree");
  QTest::mouseClick(&collapse, Qt::LeftButton);
  require(!tree.isExpanded(origin), "Collapse did not change the widget tree");
  QTest::mouseClick(&expand, Qt::LeftButton);
  require(tree.isExpanded(origin) && tree.isExpanded(render), "Expand did not expose nested branches");
  chooseNode(tree, present);
  require(location.text() == QStringLiteral("renderer.py:5:5"),
          "Inspector lost call-site location");
  require(source.toPlainText().contains(QStringLiteral("present(caption)")) &&
              source.isReadOnly() && !source.extraSelections().isEmpty() &&
              source.textCursor().blockNumber() == 4,
          "Inspector did not render and highlight the call-site source");
  require(details.toPlainText().contains(QStringLiteral("caption")) &&
              details.toPlainText().contains(QStringLiteral("preview.py:3")) &&
              details.toPlainText().contains(QStringLiteral("catalog/card.py:6:5")) &&
              details.toPlainText().contains(QStringLiteral("Review the preview handoff")),
          "Inspector lost alias, target, breadcrumb or rule evidence");
  QApplication::clipboard()->clear();
  QTest::keyClick(&tree, Qt::Key_C, Qt::ControlModifier);
  waitFor(
      [] { return QApplication::clipboard()->text().contains(QStringLiteral("renderer.py:5:5")); },
      "Copy shortcut omitted the selected call-site location");
  verifyLayout(window, {960, 620}, images);
  verifyLayout(window, {1440, 900}, images);
  std::cout << "B: Qt tree grouped the same five edges under one origin. One node click revealed "
               "argument, alias, target, breadcrumbs and the highlighted source line.\n";

  run.setFocus();
  QTest::keyClick(&run, Qt::Key_Return, Qt::ControlModifier);
  waitFor([&] { return run.isEnabled() && tree.isVisible(); },
          "Keyboard trace shortcut did not run");
  origin = tree.model()->index(0, 0);
  require(origin.isValid() && childCount(origin) == 2 && childCount(child(origin, 0)) == 1,
          "Keyboard trace omitted nested handoffs");

  select(parameter, QStringLiteral("spare"));
  require(tree.model()->rowCount() == 0, "Parameter change left stale results");
  QTest::mouseClick(&run, Qt::LeftButton);
  waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Empty trace did not finish");
  require(tree.model()->index(0, 0).isValid() && childCount(tree.model()->index(0, 0)) == 0 &&
              status.text().contains(QStringLiteral("No matching call")),
          "Empty trace did not present a meaningful status");

  const auto trace = [&] {
    QTest::mouseClick(&run, Qt::LeftButton);
    waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Additional trace did not finish");
    auto result = tree.model()->index(0, 0);
    require(result.isValid(), "Trace lost its origin");
    return result;
  };
  const auto onlyCall = [&] {
    auto result = trace();
    require(childCount(result) == 1, "Trace should contain exactly one call");
    return text(child(result, 0), 0);
  };

  select(file, QStringLiteral("a.py"));
  require(onlyCall() == QStringLiteral("print"), "Short file path did not trace");
  select(file, QStringLiteral("twins.js"));
  require(function.count() == 2 && function.itemText(0) != function.itemText(1),
          "Same-name, same-line functions have indistinguishable labels");
  require(onlyCall() == QStringLiteral("draw"), "Wrong first same-line definition");
  selectIndex(function, 1);
  require(onlyCall() == QStringLiteral("color"), "Wrong second same-line definition");

  select(file, QStringLiteral("é.py"));
  auto unicode = trace();
  require(text(unicode, 0) == QStringLiteral("témoin(prénom)") && childCount(unicode) == 1,
          "Unicode file, function or parameter was not retained");
  chooseNode(tree, child(unicode, 0));
  require(source.textCursor().positionInBlock() == QStringLiteral("    é = prénom; ").size() &&
              source.toPlainText().contains(QStringLiteral("note(é)")),
          "UTF-8 byte column did not map to the correct Qt character position");

  select(file, QStringLiteral("catalog/card.py"));
  origin = trace();
  render = child(origin, 0);
  require(render.isValid() && childCount(render) == 1, "Reloaded branch lost its child");
  present = child(render, 0);
  const auto renderer = QDir(root).filePath(QStringLiteral("renderer.py"));
  QTemporaryDir outside;
  require(outside.isValid(), "Could not create isolated source-change fixture");
  write(QDir(outside.path()), "not-indexed.py", "UNINDEXED_PREVIEW_SENTINEL\n");
  require(
      QFile::remove(renderer) &&
          QFile::link(QDir(outside.path()).filePath(QStringLiteral("not-indexed.py")), renderer),
      "Could not replace indexed source with a local fixture link");
  chooseNode(tree, present);
  require(!source.toPlainText().contains(QStringLiteral("UNINDEXED_PREVIEW_SENTINEL")) &&
              source.extraSelections().isEmpty(),
          "Changed source preview exposed a file outside the index");
  require(QFile::remove(renderer) &&
              QFile::link(QDir(outside.path()).filePath(QStringLiteral("missing.py")), renderer),
          "Could not create a dangling source link");
  chooseNode(tree, render);
  chooseNode(tree, present);
  require(source.extraSelections().isEmpty() &&
              source.placeholderText().contains(QStringLiteral("unavailable"), Qt::CaseInsensitive),
          "Dangling source link did not report an unavailable preview");
  require(QFile::remove(renderer), "Could not remove the dangling fixture link");
  write(QDir(root), "renderer.py",
        "from preview import present\n\ndef render(title):\n"
        "    caption = title\n    present(caption)  # refreshed\n");
  chooseNode(tree, render);
  chooseNode(tree, present);
  require(source.extraSelections().isEmpty() &&
              source.placeholderText().contains(QStringLiteral("Source changed")),
          "Source changed on disk without refreshing its stale index coordinates");
  window.openWorkspace(QDir(root).filePath(QStringLiteral("unavailable")));
  waitFor([&] { return open.isEnabled(); }, "Failed reopen did not finish");
  require(tree.isVisible() && tree.model()->rowCount() == 1 && run.isEnabled(),
          "Failed reopen discarded the previous usable session");
  window.openWorkspace(root);
  waitFor([&] { return status.text().startsWith(QStringLiteral("Index ready")); },
          "Reopening changed sources did not finish");
  select(file, QStringLiteral("catalog/card.py"));
  origin = trace();
  render = child(origin, 0);
  require(render.isValid() && childCount(render) == 1, "Fresh index lost the render branch");
  chooseNode(tree, child(render, 0));
  require(source.toPlainText().contains(QStringLiteral("# refreshed")) &&
              !source.extraSelections().isEmpty(),
          "Reopened index did not show refreshed source");

  QTemporaryDir empty;
  require(empty.isValid(), "Could not create an empty workspace");
  window.openWorkspace(empty.path());
  waitFor([&] { return open.isEnabled(); }, "Empty workspace did not finish");
  require(file.count() == 0 && !run.isEnabled() && !tree.isVisible(),
          "Empty workspace retained the previous trace");
  std::cout
      << "Qt checks passed for empty/error/warnings, live control state, selection, "
         "expansion, keyboard shortcuts, copy, evidence, both layouts, same-line definitions, "
         "short/Unicode paths, and changed source previews.\n";
}

struct SlowIndexState {
  std::atomic_bool started{false};
  std::atomic_bool cancelled{false};
};

class StressBackend : public sq::gui::Backend {
public:
  explicit StressBackend(std::shared_ptr<SlowIndexState> slow = {}) : slow_(std::move(slow)) {}

  sq::gui::Workspace index(const QString &directory,
                           sq::gui::IndexCancellation *cancellation) override {
    if (slow_) {
      slow_->started = true;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (!cancellation->cancelled() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      slow_->cancelled = cancellation->cancelled();
    }
    if (cancellation && !cancellation->tryPublish()) {
      throw std::runtime_error("Indexing cancelled");
    }
    const sq::gui::Parameter parameter{QStringLiteral("name"), QStringLiteral("available"),
                                       location_, 1};
    const sq::gui::Function function{QStringLiteral("available"), location_, {parameter}};
    const sq::gui::File file{QStringLiteral("a.py"), QStringLiteral("python"), {function}, {}};
    return {directory, {file}, {}};
  }

  sq::gui::TraceResult trace(const sq::gui::Parameter &parameter) override {
    sq::gui::TraceResult result;
    result.parameter = parameter;
    result.rows.columns = {"callee", "target_function", "target_parameter", "status", "argument",
                           "argument_position", "breadcrumbs", "via", "path", "call_line",
                           "target_path", "target_line"};
    const auto add = [&](QString name, std::string path) {
      result.rows.rows.push_back({name.toStdString(), {}, {}, {}, {}, {}, {}, {},
                                  std::string("a.py"), std::int64_t(1), {}, {}});
      sq::TraceRow row;
      row.origin_id = 1;
      row.argument_path = std::move(path);
      result.rows.trace_rows.push_back(std::move(row));
    };
    for (int branch = 0; branch < 8; ++branch) {
      const auto path = std::to_string(branch);
      add(QStringLiteral("Branch %1").arg(branch), path);
      for (int leaf = 0; leaf < 1400; ++leaf) {
        add(QStringLiteral("Leaf %1").arg(leaf), path + "/" + std::to_string(leaf));
      }
    }
    return result;
  }

private:
  const sq::gui::Location location_{QStringLiteral("a.py"), 1, 1};
  const std::shared_ptr<SlowIndexState> slow_;
};

void verifyStress(const QString &directory) {
  {
    sq::gui::Window window(std::make_unique<StressBackend>());
    window.show();
    window.openWorkspace(directory);
    auto &run = control<QPushButton>(window, "runTrace");
    waitFor([&] { return run.isEnabled(); }, "Synthetic large-tree workspace did not open");
    QTest::mouseClick(&run, Qt::LeftButton);
    auto &tree = control<QTreeView>(window, "callTree");
    waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Large tree did not render");
    const auto root = tree.model()->index(0, 0);
    require(root.isValid() && childCount(root) == 8 &&
                control<QLabel>(window, "statusMessage").text() == QStringLiteral("Trace complete"),
            "Large tree lost branches or completed with a warning");
    for (int branch = 0; branch < childCount(root); ++branch) {
      require(childCount(child(root, branch)) == 1400, "Large tree silently omitted nodes");
    }
    control<QPushButton>(window, "collapseTree").click();
    control<QPushButton>(window, "expandTree").click();
    require(tree.isExpanded(root), "Large trace expansion did not open the origin");
    control<QPushButton>(window, "expandTree").click();
    require(tree.isExpanded(child(root, 0)), "Large trace expansion did not find the next branch");
    require(text(child(child(root, 7), 1399)) == QStringLiteral("Leaf 1399"),
            "Large trace lost the final leaf");
  }

  auto slow = std::make_shared<SlowIndexState>();
  auto closing = std::make_unique<sq::gui::Window>(std::make_unique<StressBackend>(slow));
  closing->show();
  closing->openWorkspace(directory);
  waitFor([&] { return slow->started.load(); }, "Index worker did not start");
  closing->close();
  waitFor([&] { return slow->cancelled.load(); }, "Closing the window did not cancel indexing");
  closing.reset();
  std::cout << "Qt stress checks passed for 11,208 trace nodes and for closing during indexing.\n";
}

void verifyCodeMap(const QString &images) {
  QTemporaryDir project;
  const QDir root(project.path());
  require(project.isValid() && root.mkpath("app"), "Could not create code map fixture");
  write(root, "app/board.js",
        "function start() { build(); build(); }\n"
        "function build() { display(); }\n"
        "function display() { start(); }\n"
        "function aside() { build(); }\n");
  write(root, "empty.js", "// no definitions\n");
  auto backend = sq::gui::makeBackend();
  auto *index = backend.get();
  sq::gui::Window window(std::move(backend));
  window.resize(1280, 800);
  window.show();
  auto &tabs = control<QTabWidget>(window, "workspaceTabs");
  auto &page = control<QWidget>(window, "codeMap");
  auto &canvas = dynamic_cast<sq::gui::MapCanvas &>(control<QWidget>(window, "mapCanvas"));
  auto &status = control<QLabel>(window, "mapStatus");
  auto &find = control<QLineEdit>(window, "mapSearch");
  auto ready = [&] { return status.text().contains("nodes"); };
  tabs.setCurrentWidget(&page);
  window.openWorkspace(project.path());
  waitFor(ready, "Repository map did not finish");
  require(canvas.scene().nodes.size() == 2 && canvas.scene().edges.size() == 1 &&
              canvas.scene().edges.front().count == 5,
          "The initial map lost a cluster, an isolated file or an internal call");
  const auto center = canvas.nodeCenter("d:app");
  const auto originalZoom = canvas.zoomPercent();
  control<QPushButton>(window, "mapZoomIn").click();
  require(canvas.zoomPercent() > originalZoom, "Map zoom did not change");
  control<QPushButton>(window, "mapFit").click();
  require(canvas.zoomPercent() == originalZoom, "Map did not refit");
  QTest::mouseDClick(&canvas, Qt::LeftButton, Qt::NoModifier, center);
  waitFor([&] { return ready() && canvas.nodeCenter("f:1").x() >= 0; }, "Folder did not expand");
  QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, canvas.nodeCenter("f:1"));
  control<QPushButton>(window, "mapExpand").click();
  waitFor([&] { return ready() && canvas.scene().nodes.size() == 5; }, "File did not expand");
  control<QPushButton>(window, "mapBack").click();
  waitFor([&] { return ready() && canvas.nodeCenter("f:1").x() >= 0; }, "Map back lost the file");
  find.setText("start");
  QTest::keyClick(&find, Qt::Key_Return);
  waitFor([&] { return ready() && canvas.scene().nodes.size() == 4; }, "Two-hop focus lost a sibling");
  control<QPushButton>(window, "mapCopy").click();
  const auto query = QApplication::clipboard()->text();
  require(query == "GRAPH CALLS AROUND 1 HOPS 2 JSON;", "Copy did not preserve the focus and radius");
  const auto result = index->snapshot()->reader()->query(query.toStdString());
  int represented = 0;
  for (const auto &edge : canvas.scene().edges) represented += edge.count;
  require(result.rows.size() == 5 && represented == 5, "Map and copied query disagree on call count");
  if (!images.isEmpty()) {
    require(window.grab().save(QDir(images).filePath("code-map.png")), "Could not capture code map");
  }
  selectIndex(control<QComboBox>(window, "mapHops"), 0);
  waitFor([&] { return ready() && canvas.scene().nodes.size() == 3; }, "Radius change did not refocus");
  control<QPushButton>(window, "mapSource").click();
  waitFor([&] {
    return tabs.currentWidget() == &control<QWidget>(window, "repositoryTab") &&
           control<QPlainTextEdit>(window, "repositorySource").toPlainText().contains("function start");
  }, "Map selection did not open the source");
  tabs.setCurrentWidget(&page);
  write(root, "app/board.js", "function renamed() {}\n");
  control<QPushButton>(window, "reloadWorkspace").click();
  waitFor([&] { return ready() && canvas.scene().edges.isEmpty() && canvas.scene().nodes.size() == 2; },
          "Map reload retained stale calls");
  require(!control<QPushButton>(window, "mapBack").isEnabled() &&
              control<QPushButton>(window, "mapCopy").isHidden(), "Map retained stale identities");
  std::cout << "Code map expansion, zoom, focus, query parity, source and reload passed.\n";
}

void verifyRepository(const QString &images) {
  QTemporaryDir project;
  QTemporaryDir cache;
  require(project.isValid() && cache.isValid(), "Failed to create repository fixtures");
  QDir root(project.path());
  require(root.mkdir("greetings") && root.cd("greetings"), "Failed to create sample folder");
  const QByteArray source =
      "function welcome(name) { greet(name); }\n"
      "function greet(person) { display(person); }\n"
      "function display(text) { return text; }\n";
  write(root, "greetings.js", source);
  sq::gui::Window window(sq::gui::makeBackend(cache.path()));
  window.resize(1320, 840);
  window.show();
  window.openWorkspace(root.absolutePath());
  auto &reload = control<QPushButton>(window, "reloadWorkspace");
  auto &tabs = control<QTabWidget>(window, "workspaceTabs");
  auto &tree = control<QTreeView>(window, "repositoryTree");
  auto &preview = control<QPlainTextEdit>(window, "repositorySource");
  tabs.setCurrentWidget(&control<QWidget>(window, "repositoryTab"));
  waitFor([&] { return reload.isEnabled() && tree.model()->rowCount() == 1; },
          "Could not open repository tab");
  const auto file = tree.model()->index(0, 0);
  tree.expand(file);
  tree.setCurrentIndex(tree.model()->index(1, 0, file));
  const auto selected = [&] {
    return tree.currentIndex().data().toString() == QStringLiteral("greet") &&
           preview.textCursor().blockNumber() == 1 &&
           window.findChildren<QFrame *>(QStringLiteral("callGraphSite")).size() == 2;
  };
  waitFor(selected, "The repository selection did not update the graph and source together");
  QDirIterator entries(cache.path(), {"*.sqcache"}, QDir::Files, QDirIterator::Subdirectories);
  require(entries.hasNext(), "Opt-in desktop cache did not publish a parsed record");
  if (!images.isEmpty()) {
    QTest::qWait(80);
    require(window.grab().save(QDir(images).filePath("repository.png")), "Failed to capture repository");
  }
  write(root, "addition.js", "function greet(other) {}\n");
  reload.click();
  waitFor([&] { return reload.isEnabled() && tree.model()->rowCount() == 2 && selected(); },
          "Adding a namesake did not preserve the selected definition");
  write(root, "greetings.js", "\n" + source);
  reload.click();
  waitFor([&] { return reload.isEnabled() && !tree.currentIndex().isValid() &&
                       preview.toPlainText().isEmpty(); },
          "A stale selection survived a changed function location");
  std::cout << "Repository tree, graph, source preview, cache and refresh checks passed.\n";
}

void verifyUnicodePositions() {
  QTemporaryDir fixture;
  require(fixture.isValid(), "Could not create Unicode preview fixture");
  const QDir root(fixture.path());
  // The target lies beyond 4 MiB and after enough lines to slide the preview.
  write(root, "large.js", QByteArray("// " + QByteArray(1024, 'x') + "\n").repeated(4200) +
                              "function large(name) { note(name); }\n");
  write(root, "bom.js", QByteArray::fromHex("efbbbf") + "function demo(name) { note(name); }\n");
  write(root, "paragraph.js",
        QByteArray("function split(name) {\n  const a = \"left") + QByteArray::fromHex("e280a9") +
            "right\"; note(name);\n}\n");

  sq::gui::Window window(sq::gui::makeBackend());
  window.resize(1200, 840);
  window.show();
  window.activateWindow();
  window.openWorkspace(root.path());
  auto &file = control<QComboBox>(window, "fileSelector");
  auto &run = control<QPushButton>(window, "runTrace");
  auto &tree = control<QTreeView>(window, "callTree");
  auto &source = control<QPlainTextEdit>(window, "sourcePreview");
  auto &location = control<QLabel>(window, "sourceLocation");
  waitFor([&] { return run.isEnabled() && file.count() == 3; },
          "Could not index Unicode preview fixtures");

  const auto traceFile = [&](const QString &path) {
    select(file, path);
    QTest::mouseClick(&run, Qt::LeftButton);
    waitFor([&] { return run.isEnabled() && tree.isVisible() && tree.model()->rowCount() == 1; },
            "Unicode preview trace did not render");
    auto origin = tree.model()->index(0, 0);
    require(childCount(origin) == 1, "Unicode preview trace lost its call");
    return origin;
  };
  const auto pointsAt = [&](const QString &text) {
    auto cursor = source.textCursor();
    return cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor,
                               static_cast<int>(text.size())) &&
           cursor.selectedText() == text;
  };

  auto origin = traceFile(QStringLiteral("bom.js"));
  require(location.text() == QStringLiteral("bom.js:1:18") &&
              source.textCursor().blockNumber() == 0 && pointsAt(QStringLiteral("name")),
          "UTF-8 BOM displaced the parameter highlight");
  chooseNode(tree, child(origin, 0));
  require(location.text() == QStringLiteral("bom.js:1:26") &&
              pointsAt(QStringLiteral("note(name)")),
          "UTF-8 BOM displaced a call on the first line");

  origin = traceFile(QStringLiteral("paragraph.js"));
  chooseNode(tree, child(origin, 0));
  require(location.text() == QStringLiteral("paragraph.js:2:29") &&
              source.textCursor().blockNumber() == 1 && source.blockCount() == 4 &&
              pointsAt(QStringLiteral("note(name)")),
          "U+2029 introduced a preview line or displaced the call highlight");

  origin = traceFile(QStringLiteral("large.js"));
  chooseNode(tree, child(origin, 0));
  waitFor([&] { return pointsAt(QStringLiteral("note(name)")); },
          "The asynchronous large-file preview did not finish");
  require(location.text() == QStringLiteral("large.js:4201:24") &&
              pointsAt(QStringLiteral("note(name)")) &&
              source.toPlainText().size() <= 65536 && source.toolTip().contains("420"),
          "A large source lost the original call location or exceeded the preview budget");

  std::cout << "Qt Unicode preview checks passed for BOM parameters, U+2029 and large sources.\n";
}

struct ReaderGate {
  std::atomic<bool> holdNext{false};
  std::atomic<bool> failNextIndex{false};
  std::atomic<bool> holdNextIndex{false};
  std::atomic<bool> indexHeld{false};
  std::atomic<bool> held{false};
  std::mutex mutex;
  std::condition_variable released;
};

class HeldSnapshot final : public sq::gui::QuerySnapshot {
public:
  HeldSnapshot(std::shared_ptr<const sq::gui::QuerySnapshot> snapshot, ReaderGate &gate)
      : snapshot_(std::move(snapshot)), gate_(gate) {}

  std::unique_ptr<sq::QueryEngine> reader() const override {
    if (gate_.holdNext.exchange(false)) {
      std::unique_lock lock(gate_.mutex);
      gate_.held = true;
      if (!gate_.released.wait_for(lock, std::chrono::seconds(5), [this] { return !gate_.held; })) {
        throw std::runtime_error("Held reader was not released");
      }
    }
    return snapshot_->reader();
  }

  const std::vector<sq::Rule> &rules() const override { return snapshot_->rules(); }

private:
  std::shared_ptr<const sq::gui::QuerySnapshot> snapshot_;
  ReaderGate &gate_;
};

class HoldingBackend final : public sq::gui::Backend {
public:
  explicit HoldingBackend(ReaderGate &gate) : gate_(gate), native_(sq::gui::makeBackend()) {}

  sq::gui::Workspace index(const QString &directory,
                           sq::gui::IndexCancellation *cancellation) override {
    if (gate_.failNextIndex.exchange(false)) throw sq::QueryError("Fixture reload failed");
    if (gate_.holdNextIndex.exchange(false)) {
      std::unique_lock lock(gate_.mutex);
      gate_.indexHeld = true;
      if (!gate_.released.wait_for(lock, std::chrono::seconds(5), [this] { return !gate_.indexHeld; })) {
        throw std::runtime_error("Held index was not released");
      }
    }
    return native_->index(directory, cancellation);
  }
  sq::gui::TraceResult trace(const sq::gui::Parameter &parameter) override {
    return native_->trace(parameter);
  }
  std::shared_ptr<const sq::gui::QuerySnapshot> snapshot() const override {
    const auto snapshot = native_->snapshot();
    return snapshot ? std::make_shared<HeldSnapshot>(snapshot, gate_) : nullptr;
  }

private:
  ReaderGate &gate_;
  std::unique_ptr<sq::gui::Backend> native_;
};

void verifyEditorNavigation() {
  QTemporaryDir folder;
  require(folder.isValid(), "Could not create navigation fixture");
  write(QDir(folder.path()), "demo's.js", "function greet(name) { show(name); }\n");
  sq::gui::Window window(sq::gui::makeBackend());
  window.show();
  window.activateWindow();
  control<QTabWidget>(window, "workspaceTabs").setCurrentWidget(&control<QWidget>(window, "queryWorkspace"));
  auto &editor = control<QPlainTextEdit>(window, "queryEditor");
  auto &table = control<QTableView>(window, "queryResults");
  auto &history = control<QTreeWidget>(window, "queryHistory");
  auto &reload = control<QPushButton>(window, "reloadWorkspace");
  window.openWorkspace(folder.path());
  waitFor([&] { return reload.isEnabled(); }, "Navigation fixture did not open");
  const auto run = [&] {
    control<QPushButton>(window, "runQuery").click();
    auto *request = history.topLevelItem(0);
    waitFor([&] { return request && request->childCount() == 1; }, "Navigation query did not finish");
  };
  require(editor.lineWrapMode() == QPlainTextEdit::WidgetWidth, "Editor should wrap to the viewport");
  editor.setFocus();
  waitFor([&] { return editor.hasFocus(); }, "Query editor did not receive focus");
  editor.setPlainText(QStringLiteral("OVER"));
  editor.moveCursor(QTextCursor::End);
  QTest::keyClick(&editor, Qt::Key_Space, Qt::ControlModifier);
  waitFor([&] { return editor.toPlainText() == QStringLiteral("OVERVIEW"); }, "Missing completion");
  editor.insertPlainText(QStringLiteral(";"));
  run();
  require(table.model()->rowCount() == 1, "Overview should show the fixture function");
  table.setCurrentIndex(table.model()->index(0, 0));
  auto &menu = control<QMenu>(window, "exploreFunction");
  QMetaObject::invokeMethod(&menu, "aboutToShow");
  const auto choose = [&](const QString &label) {
    for (auto *action : menu.actions()) {
      if (action->text() == label) { action->trigger(); return; }
    }
    throw std::runtime_error("Missing function action");
  };
  choose(QStringLiteral("Trace name"));
  require(editor.toPlainText() == QStringLiteral("TRACE PARAMETER 'name' IN 'greet' FILE 'demo''s.js';"),
          "Parameter action lost the exact function and file");
  choose(QStringLiteral("Locate uses of name"));
  run();
  require(table.model()->rowCount() == 1 && table.model()->index(0, 5).data().toString() == QStringLiteral("show"),
          "Parameter navigation did not return the receiving call");
  require(control<QLabel>(window, "querySourceLocation").text().startsWith(QStringLiteral("demo's.js:1:")),
          "Parameter use did not preview the source");
  const auto build = [&](const QString &command) {
    QTimer::singleShot(0, &window, [&] {
      control<QComboBox>(window, "builderCommand").setCurrentText(command);
      control<QLineEdit>(window, "builderName").setText(QStringLiteral(":name"));
      qobject_cast<QDialog *>(QApplication::activeModalWidget())->accept();
    });
    control<QPushButton>(window, "queryBuilder").click();
  };
  build(QStringLiteral("Locate parameter"));
  require(editor.toPlainText() == QStringLiteral("LOCATE ':name';"), "Incorrect parameter draft");
  build(QStringLiteral("Overview summary"));
  require(editor.toPlainText() == QStringLiteral("OVERVIEW SUMMARY;"), "Incorrect summary draft");
  std::cout << "Qt editor completion, function actions, parameter source navigation and builders passed.\n";
}

void verifyQueryWorkspace(const QString &binary, const QString &root, const QString &images) {
  QFile callers(QDir(root).filePath(QStringLiteral("catalog/card.py")));
  require(callers.open(QIODevice::Append), "Could not add an incoming caller");
  require(callers.write("\ndef schedule(label):\n    browse(label, None)\n") > 0,
          "Could not write an incoming caller");
  callers.close();
  ReaderGate gate;
  sq::gui::Window window(std::make_unique<HoldingBackend>(gate));
  window.show();
  window.activateWindow();
  auto &tabs = control<QTabWidget>(window, "workspaceTabs");
  auto &experiments = control<QWidget>(window, "experimentsPanel");
  require(tabs.indexOf(&experiments) >= 0, "Experiments panel missing from desktop tabs");
  tabs.setCurrentWidget(&experiments);
  require(control<QComboBox>(window, "experimentSelector").count() == 8,
          "The desktop must expose all eight experiments");
  require(!control<QPushButton>(window, "experimentCancel").isEnabled(),
          "Opening the panel must not start an experiment");
  auto &editor = control<QPlainTextEdit>(window, "queryEditor");
  auto &run = control<QPushButton>(window, "runQuery");
  auto &reload = control<QPushButton>(window, "reloadWorkspace");
  auto &history = control<QTreeWidget>(window, "queryHistory");
  auto &table = control<QTableView>(window, "queryResults");
  auto &tree = control<QTreeView>(window, "queryTree");
  auto &notices = control<QPlainTextEdit>(window, "queryNotice");
  auto &source = control<QPlainTextEdit>(window, "querySourcePreview");
  auto &sourceLocation = control<QLabel>(window, "querySourceLocation");
  auto &metadata = control<QLabel>(window, "queryMetadata");
  tabs.setCurrentWidget(&control<QWidget>(window, "queryWorkspace"));
  const auto submit = [&](const QString &text) {
    editor.setPlainText(text);
    run.click();
    return history.topLevelItem(0);
  };
  const auto finish = [&](QTreeWidgetItem *request, int count) {
    waitFor([&] { return request->childCount() == count; }, "Query request did not finish");
  };

  auto *request = submit(QStringLiteral("DANGEROUS 'strcpy';"));
  finish(request, 1);
  require(table.model()->rowCount() >= 2 && table.model()->index(0, 1).data().toString().contains(QStringLiteral("strcpy")),
          "Exact offline migration lookup requires a root");
  request = submit(QStringLiteral("DANGEROUS 'unknown_local_example';"));
  finish(request, 1);
  require(table.model()->rowCount() == 2 && table.model()->index(0, 1).data().toString().contains(QStringLiteral("No reference entry")),
          "Unknown offline API returned the wrong coverage message");

  window.openWorkspace(root);
  waitFor([&] { return reload.isEnabled(); }, "Query workspace did not index fixture");
  require(metadata.text().contains(QStringLiteral("Generation 1")), "Initial query generation missing");
  request = submit(QStringLiteral("WITH fixture AS (SELECT :missing) SELECT * FROM fixture;"));
  finish(request, 1);
  require(notices.toPlainText().contains(QStringLiteral("missing"), Qt::CaseInsensitive),
          "Missing binding was not reported");

  QTimer::singleShot(0, &window, [&] {
    control<QLineEdit>(window, "bindingName").setText(QStringLiteral("typed"));
    control<QComboBox>(window, "bindingType").setCurrentText(QStringLiteral("INTEGER"));
    control<QPlainTextEdit>(window, "bindingValue").setPlainText(QStringLiteral("17"));
    control<QPushButton>(window, "setBinding").click();
    auto *apply = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (apply) apply->accept();
  });
  control<QPushButton>(window, "queryBindings").click();
  request = submit(QStringLiteral("SELECT :typed AS n, NULL AS missing, 'NULL' AS text, char(10) AS control;"));
  finish(request, 1);
  const auto *model = table.model();
  require(model->index(0, 0).data(Qt::UserRole + 2).toLongLong() == 17 &&
          model->index(0, 0).data(Qt::UserRole + 3).toString() == QStringLiteral("INTEGER") &&
          !model->index(0, 1).data(Qt::UserRole + 2).isValid() &&
          model->index(0, 2).data(Qt::UserRole + 3).toString() == QStringLiteral("TEXT") &&
          model->index(0, 3).data().toString() == QStringLiteral("\\x0a"), "Typed cells or escaping differ");

  request = submit(QStringLiteral("DEFINITIONS 'browse'; CALLS FROM 'browse'; LOCATE 'catalog/card.py' LINE 6;"));
  finish(request, 3);
  require(model->rowCount() == 1 && sourceLocation.text() == QStringLiteral("catalog/card.py:4:1"),
          "Definition result did not navigate to the indexed byte location");
  history.setCurrentItem(request->child(1));
  require(model->rowCount() == 2 && source.toPlainText().contains(QStringLiteral("render(title)")),
          "Call-site results or source location differ");
  history.setCurrentItem(request->child(2));
  require(model->rowCount() >= 1 && sourceLocation.text().startsWith(QStringLiteral("catalog/card.py:6")),
          "LOCATE evidence did not link to the source line");
  request = submit(QStringLiteral("TRACE PARAMETER 'label' IN 'browse' FILE 'catalog/card.py';"));
  finish(request, 1);
  auto origin = tree.model()->index(0, 0);
  require(tree.isVisible() && childCount(origin) == 3 &&
          text(origin, 0) == QStringLiteral("browse(label)"), "Workspace trace lost branch topology");
  require(sourceLocation.text() == QStringLiteral("catalog/card.py:4:12"),
          "Tree did not preview the parameter declaration");
  auto hop = child(origin, 0);
  tree.setCurrentIndex(hop);
  require(sourceLocation.text() == QStringLiteral("catalog/card.py:6:5"), "Tree did not preview the call site");
  const auto provenance = hop.data(Qt::ToolTipRole).toString();
  require(provenance.contains(QStringLiteral("Assignment to title at catalog/card.py:5:5")) &&
              provenance.contains(QStringLiteral("Argument at catalog/card.py:6:12")) &&
              provenance.contains(QStringLiteral("Receiving parameter at renderer.py:3:12")),
          "Workspace trace lost structural provenance coordinates");
  require(text(child(hop, 0), 0).contains(QStringLiteral("preview handoff")),
          "Workspace trace did not display the matched rule");
  auto incoming = child(origin, 2);
  require(text(incoming, 0) == QStringLiteral("Incoming callers") && childCount(incoming) == 1 &&
              text(child(incoming, 0), 0).contains(QStringLiteral("schedule argument 1")),
          "Workspace trace lost incoming callers");
  tree.setCurrentIndex(child(incoming, 0));
  require(sourceLocation.text() == QStringLiteral("catalog/card.py:13:12") &&
              source.toPlainText().contains(QStringLiteral("browse(label, None)")),
          "Tree did not preview the incoming argument");
  control<QComboBox>(window, "queryTraceFormat").setCurrentIndex(1);
  require(model->rowCount() == 5, "Classic view lost trace evidence");
  control<QPushButton>(window, "copyQueryStatus").click();
  const auto statusLines = QApplication::clipboard()->text().trimmed().split(u'\n');
  const auto labels = QJsonDocument::fromJson(statusLines.last().toUtf8()).object()
                          .value(QStringLiteral("labels")).toArray();
  require(labels.size() == 1 && labels.first().toObject().value(QStringLiteral("rule")) ==
              QStringLiteral("preview handoff"),
          "Query status omitted the indexed rule match");

  const auto script = QStringLiteral("-- id: architecture\nSELECT count(*) AS total FROM files;\n"
                                     "-- id: broken\nSELECT missing FROM files;\n"
                                     "-- id: zero\nSELECT id FROM files WHERE 0;\n");
  QTemporaryDir pack;
  write(QDir(pack.path()), "pack.sql", script.toUtf8());
  const auto packfile = QDir(pack.path()).filePath(QStringLiteral("pack.sql"));
  QTimer::singleShot(0, &window, [&] {
    auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
    if (dialog) {
      dialog->selectFile(packfile);
      QMetaObject::invokeMethod(dialog, "accept");
    }
  });
  control<QPushButton>(window, "openQueryScript").click();
  require(editor.toPlainText() == script, "Open script did not load the original statements");
  control<QSpinBox>(window, "queryJobs").setValue(2);
  control<QCheckBox>(window, "queryStrict").setChecked(true);
  run.click();
  request = history.topLevelItem(0);
  finish(request, 3);
  require(request->text(1) == QStringLiteral("Strict failed"), "Strict request lost partial coverage or invalid query");
  control<QPushButton>(window, "copyQueryStatus").click();
  const auto desktop = QApplication::clipboard()->text().toUtf8().trimmed().split('\n');
  QProcess native;
  native.start(binary, {root, QStringLiteral("--pack"), packfile, QStringLiteral("--jobs"),
                        QStringLiteral("2"), QStringLiteral("--strict"), QStringLiteral("--status-json")});
  require(native.waitForFinished(5000) && native.exitCode() == 1, "Strict CLI pack exit status differs");
  const auto cli = native.readAllStandardOutput().trimmed().split('\n');
  require(desktop.size() == 4 && desktop.size() == cli.size(), "Pack status count differs from CLI");
  for (qsizetype line = 0; line < cli.size(); ++line) {
    const auto nativeRecord = QJsonDocument::fromJson(cli.at(line));
    const auto guiRecord = QJsonDocument::fromJson(desktop.at(line));
    require(nativeRecord.isObject() && nativeRecord == guiRecord, "CLI and desktop pack records differ");
  }

  const auto selection = editor.document()->find(QStringLiteral("SELECT id FROM files WHERE 0;"));
  require(!selection.isNull(), "Could not select the loaded script statement");
  editor.setTextCursor(selection);
  run.click();
  request = history.topLevelItem(0);
  finish(request, 1);
  control<QPushButton>(window, "copyQueryStatus").click();
  const auto selectedStatus = QApplication::clipboard()->text().toUtf8().trimmed().split('\n');
  const auto selectedRecord = QJsonDocument::fromJson(selectedStatus.last()).object();
  require(selectedRecord.value(QStringLiteral("source")).toString() == packfile &&
          selectedRecord.value(QStringLiteral("line")).toInt() == 6,
          "Selected statements lost the source script line number");
  control<QSpinBox>(window, "queryJobs").setValue(1);
  control<QCheckBox>(window, "queryContinueOnError").setChecked(false);
  request = submit(QStringLiteral("-- id: query-2\nSELECT 1;\nSELECT 2;"));
  finish(request, 1);
  require(notices.toPlainText().contains(QStringLiteral("duplicate query ID")),
          "Serial fail-fast skipped whole-pack identifier validation");
  control<QCheckBox>(window, "queryContinueOnError").setChecked(true);
  gate.holdNext = true;
  auto *old = submit(QStringLiteral("SELECT count(*) FROM files;"));
  waitFor([&] { return gate.held.load(); }, "First request did not retain a held reader");
  auto *fast = submit(QStringLiteral("SELECT 99;"));
  finish(fast, 1);
  require(old->childCount() == 0, "Held request blocked or contaminated fast request");
  write(QDir(root), "after_reload.py", "def more(label):\n    print(label)\n");
  reload.click();
  waitFor([&] { return metadata.text().contains(QStringLiteral("Generation 2")); }, "Reload generation did not advance");
  auto *fresh = submit(QStringLiteral("SELECT count(*) FROM files;"));
  finish(fresh, 1);
  require(model->index(0, 0).data(Qt::UserRole + 2).toInt() == 9, "New reader missed reloaded file");
  {
    const std::lock_guard lock(gate.mutex);
    gate.held = false;
  }
  gate.released.notify_all();
  finish(old, 1);
  history.setCurrentItem(old->child(0));
  require(model->index(0, 0).data(Qt::UserRole + 2).toInt() == 8 && old->toolTip(0).contains(QStringLiteral("generation 1")),
          "Held reader did not finish on its original generation");
  window.openWorkspace(QDir(root).filePath(QStringLiteral("missing")));
  waitFor([&] { return reload.isEnabled(); }, "Bad folder attempt did not reset controls");
  require(metadata.text().contains(QStringLiteral("Generation 2")), "Bad folder discarded successful generation");
  gate.failNextIndex = true;
  reload.click();
  waitFor([&] { return reload.isEnabled(); }, "Failed reload did not reset controls");
  require(metadata.text().contains(QStringLiteral("Generation 2")), "Failed reload discarded successful generation");
  request = submit(QStringLiteral("SELECT :typed;"));
  finish(request, 1);
  require(model->index(0, 0).data(Qt::UserRole + 2).toInt() == 17, "Binding did not survive reload");

  QTemporaryDir replacement;
  require(replacement.isValid(), "Could not create replacement fixture");
  write(QDir(replacement.path()), "new.py", "def alternate(value):\n    print(value)\n");
  auto &cancel = control<QPushButton>(window, "cancelIndex");
  auto &workspaceLabel = control<QLabel>(window, "workspaceLabel");
  auto &fileBox = control<QComboBox>(window, "fileSelector");
  const auto originalWorkspace = workspaceLabel.toolTip();
  const auto originalFile = fileBox.currentText();
  require(!cancel.isVisible() && !cancel.isEnabled(), "Idle window allows index cancellation");
  gate.holdNextIndex = true;
  window.openWorkspace(replacement.path());
  waitFor([&] { return gate.indexHeld.load(); }, "Index worker did not hold the replacement workspace");
  require(cancel.isVisible() && cancel.isEnabled() && !reload.isEnabled(),
          "Index cancellation control did not become available");
  request = submit(QStringLiteral("SELECT count(*) FROM files;"));
  finish(request, 1);
  require(model->index(0, 0).data(Qt::UserRole + 2).toInt() == 9,
          "Running an index prevented queries on the previous snapshot");
  cancel.click();
  require(!cancel.isEnabled(), "Cancel is still enabled after requesting cancellation");
  {
    const std::lock_guard lock(gate.mutex);
    gate.indexHeld = false;
  }
  gate.released.notify_all();
  waitFor([&] { return reload.isEnabled(); }, "Cancelled index did not restore controls");
  require(!cancel.isVisible() &&
              control<QLabel>(window, "statusMessage").text() == QStringLiteral("Indexing cancelled") &&
              metadata.text().contains(QStringLiteral("Generation 2")) &&
              workspaceLabel.toolTip() == originalWorkspace && fileBox.currentText() == originalFile,
          "Cancelling the replacement changed the open workspace");
  request = submit(QStringLiteral("SELECT count(*) FROM files;"));
  finish(request, 1);
  require(model->index(0, 0).data(Qt::UserRole + 2).toInt() == 9,
          "Cancelling the replacement changed its query snapshot");

  control<QCheckBox>(window, "queryStrict").setChecked(false);
  reload.click();
  waitFor([&] { return metadata.text().contains(QStringLiteral("Generation 3")); }, "Fixture did not reload for final layout");
  request = submit(QStringLiteral("DEFINITIONS 'browse';"));
  finish(request, 1);
  for (const auto &size : {QSize(960, 620), QSize(1440, 900)}) {
    window.resize(size);
    QTest::qWait(20);
    require(window.size() == size && run.isVisible() && editor.isVisible() && table.isVisible() && source.isVisible(),
            "Query workspace does not fit the supported viewport");
    if (!images.isEmpty()) {
      require(window.grab().save(QDir(images).filePath(QStringLiteral("query-workspace-%1x%2.png")
                    .arg(size.width()).arg(size.height()))), "Could not capture query workspace");
    }
  }
  QTemporaryDir lifecycle;
  require(lifecycle.isValid(), "Could not create lifecycle fixture");
  const QDir lifecycleRoot(lifecycle.path());
  write(lifecycleRoot, "app.js", "import { caption } from './layout.js';\nimport { show } from './board.js';\n\n"
      "export function publish(title, compact) {\n  let label = caption(title);\n"
      "  if (compact) {\n    label = '…';\n  } else {\n    show(label);\n  }\n  show(label);\n}\n");
  write(lifecycleRoot, "layout.js", "export function caption(text) {\n  let rendered = text;\n  return rendered;\n}\n");
  write(lifecycleRoot, "board.js", "export function show(item) {\n  return item;\n}\n");
  window.openWorkspace(lifecycle.path());
  waitFor([&] { return metadata.text().contains(QStringLiteral("Generation 4")); },
          "Lifecycle fixture did not index");
  QTimer::singleShot(0, &window, [&] {
    control<QComboBox>(window, "builderCommand").setCurrentText(QStringLiteral("Lifecycle"));
    control<QLineEdit>(window, "builderFile").setText(QStringLiteral("app.js"));
    control<QSpinBox>(window, "builderLine").setValue(4);
    control<QSpinBox>(window, "builderColumn").setValue(25);
    control<QLineEdit>(window, "builderTarget").setText(QStringLiteral("board.js"));
    control<QSpinBox>(window, "builderTargetColumn").setValue(22);
    control<QSpinBox>(window, "builderDepth").setValue(32);
    if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) dialog->accept();
  });
  control<QPushButton>(window, "queryBuilder").click();
  require(editor.toPlainText() == QStringLiteral("LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 "
                                                 "TO 'board.js' LINE 1 COLUMN 22 DEPTH 32;"),
          "Lifecycle builder altered a coordinate");
  run.click();
  request = history.topLevelItem(0);
  finish(request, 1);
  native.start(binary, {lifecycle.path(), QStringLiteral("-q"), editor.toPlainText()});
  require(native.waitForFinished(5000) && native.exitCode() == 0, "CLI lifecycle command failed");
  const auto lifecycleRows = native.readAllStandardOutput().trimmed().split('\n');
  require(model->rowCount() > 0 && model->rowCount() == lifecycleRows.size() - 2,
          "Desktop and CLI lifecycle result counts differ");
  int destinationRow = -1;
  for (int row = 0; row < model->rowCount(); ++row) {
    for (int column = 0; column < model->columnCount(); ++column) {
      if (model->headerData(column, Qt::Horizontal).toString() == QStringLiteral("path") &&
          model->index(row, column).data().toString() == QStringLiteral("board.js")) destinationRow = row;
    }
  }
  require(destinationRow >= 0, "Lifecycle did not display selected destination evidence");
  table.setCurrentIndex(model->index(destinationRow, 0));
  require(sourceLocation.text().startsWith(QStringLiteral("board.js:1:22")),
          "Lifecycle destination did not link to its exact source coordinate");
  const auto noMatches = QStringLiteral("SELECT path FROM files WHERE 0;");
  control<QCheckBox>(window, "queryStrict").setChecked(true);
  const auto verifyStrictEmpty = [&](const QString &directory, bool empty) {
    request = submit(noMatches);
    finish(request, 1);
    require(request->text(1) == (empty ? QStringLiteral("Strict failed") : QStringLiteral("Done")) &&
            request->child(0)->text(1) == QStringLiteral("ok") && model->rowCount() == 0,
            "Desktop conflated empty coverage with a zero-row query");
    control<QPushButton>(window, "copyQueryStatus").click();
    const auto guiLines = QApplication::clipboard()->text().toUtf8().trimmed().split('\n');
    native.start(binary, {directory, QStringLiteral("-q"), noMatches,
                          QStringLiteral("--strict"), QStringLiteral("--status-json")});
    require(native.waitForFinished(5000) && native.exitCode() == (empty ? 1 : 0),
            "CLI strict coverage status differs from desktop");
    const auto cliLines = native.readAllStandardOutput().trimmed().split('\n');
    require(guiLines.size() == 2 && cliLines.size() == 2, "Strict zero-row coverage records missing");
    const auto guiCoverage = QJsonDocument::fromJson(guiLines.front());
    const auto cliCoverage = QJsonDocument::fromJson(cliLines.front());
    require(guiCoverage == cliCoverage && guiCoverage.object().value(QStringLiteral("complete")).toBool() == !empty,
            "Desktop strict coverage record differs from native CLI");
  };
  verifyStrictEmpty(lifecycle.path(), false);
  QTemporaryDir emptyProject;
  require(emptyProject.isValid(), "Could not create empty project");
  window.openWorkspace(emptyProject.path());
  waitFor([&] { return metadata.text().contains(QStringLiteral("Generation 5")); }, "Empty root did not create an index");
  verifyStrictEmpty(emptyProject.path(), true);
  std::cout << "Desktop query parity passed for typed values, navigation, trace tree/table, strict pack records, retained generations and lifecycle coordinates.\n";
}

void verifyLargeQueryTrace() {
  QTemporaryDir fixture;
  require(fixture.isValid(), "Could not create a branching trace fixture");
  QByteArray source;
  constexpr int depth = 15;
  for (int step = 0; step < depth; ++step) {
    const auto name = QByteArray::number(step);
    const auto next = QByteArray::number(step + 1);
    source += "function step" + name + "(x) { step" + next + "(x); step" + next + "(x); }\n";
  }
  source += "function step15(x) {}\n";
  write(QDir(fixture.path()), "tree.js", source);
  sq::gui::Window window(sq::gui::makeBackend());
  window.show();
  window.openWorkspace(fixture.path());
  auto &run = control<QPushButton>(window, "runQuery");
  auto &editor = control<QPlainTextEdit>(window, "queryEditor");
  auto &history = control<QTreeWidget>(window, "queryHistory");
  auto &tree = control<QTreeView>(window, "queryTree");
  auto &table = control<QTableView>(window, "queryResults");
  auto &format = control<QComboBox>(window, "queryTraceFormat");
  auto &notice = control<QPlainTextEdit>(window, "queryNotice");
  auto &tabs = control<QTabWidget>(window, "workspaceTabs");
  waitFor([&] { return control<QPushButton>(window, "reloadWorkspace").isEnabled(); },
          "Branching trace fixture was not indexed");
  tabs.setCurrentWidget(&control<QWidget>(window, "queryWorkspace"));
  const auto submit = [&] {
    run.click();
    auto *request = history.topLevelItem(0);
    require(QTest::qWaitFor([&] { return request->childCount() == 1; }, 20000),
            "Branching query did not finish");
    return request;
  };
  editor.setPlainText(QStringLiteral("TRACE PARAMETER 'x' IN 'step0' TO 'step3';"));
  submit();
  auto node = tree.model()->index(0, 0);
  require(childCount(node) == 2 && text(child(node, 0)) == QStringLiteral("Earlier hop omitted"),
          "Filtered trace lost omitted ancestors");
  {
    const QAbstractItemModelTester modelTester(tree.model(), QAbstractItemModelTester::FailureReportingMode::Fatal);
  }
  node = child(child(node, 0), 0);
  require(text(node) == QStringLiteral("Earlier hop omitted") &&
              text(child(node, 0)).startsWith(QStringLiteral("step3(x)")),
          "Filtered trace lost its terminal evidence or parent topology");
  editor.setPlainText(QStringLiteral("TRACE PARAMETER 'x' IN 'step0';"));
  auto *older = submit();
  require(table.model()->rowCount() == (1 << (depth + 1)) - 2, "Large query lost rows");
  node = tree.model()->index(0, 0);
  for (int hop = 0; hop < depth; ++hop) {
    require(childCount(node) == 2, "Large query lost a branch");
    tree.expand(node);
    node = child(node, 1);
  }
  chooseNode(tree, node);
  require(text(node).contains(QStringLiteral("step15(x)")), "Large query could not navigate to the final hop");
  format.setCurrentIndex(1);
  require(table.isVisible() && table.model()->rowCount() == (1 << (depth + 1)) - 2,
          "Classic view lost large trace rows");
  auto *newer = submit();
  history.setCurrentItem(older->child(0));
  require(notice.isVisible() && notice.toPlainText().contains(QStringLiteral("newer large trace")),
          "Expired large trace history did not explain how to restore rows");
  history.setCurrentItem(newer->child(0));
  require(table.isVisible() && table.model()->rowCount() == (1 << (depth + 1)) - 2,
          "Large trace replacement lost the latest result");
  std::cout << "Query trace checks passed for filtered branches, 65,534 rows, and large-result history.\n";
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    const auto args = app.arguments();
    require(args.size() >= 2 && args.size() <= 3,
            "Usage: guitest NATIVE_CLI [SCREENSHOT_DIRECTORY]");
    const auto images = args.value(2);
    require(images.isEmpty() || QDir().mkpath(images), "Could not create screenshot directory");
    QTemporaryDir fixture;
    require(fixture.isValid(), "Could not create the synthetic fixture");
    buildFixture(QDir(fixture.path()));
    verifyClassic(args.at(1), fixture.path());
    sq::gui::applyAppearance();
    verifyEditorNavigation();
    verifyUnicodePositions();
    verifyRepository(images);
    verifyCodeMap(images);
    verifyWidgets(fixture.path(), images);
    verifyStress(fixture.path());
    verifyQueryWorkspace(args.at(1), fixture.path(), images);
    verifyLargeQueryTrace();
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "GUI A/B failed: " << error.what() << '\n';
    return 1;
  }
}
