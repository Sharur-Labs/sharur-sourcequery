#include "window.hpp"

#include <QApplication>
#include <QClipboard>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QLabel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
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
#include <QTreeWidget>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <iostream>
#include <stdexcept>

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

void chooseNode(QTreeWidget &tree, QTreeWidgetItem *item) {
  tree.scrollToItem(item);
  const auto region = tree.visualItemRect(item);
  require(region.isValid() && !region.isEmpty(), "Tree item is not visible");
  QTest::mouseClick(tree.viewport(), Qt::LeftButton, Qt::NoModifier, region.center());
  require(tree.currentItem() == item, "The selected trace node did not change");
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
                                "FILE 'catalog/card.py' DEPTH 4")});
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
  auto &depth = control<QSpinBox>(window, "depthSelector");
  auto &run = control<QPushButton>(window, "runTrace");
  auto &open = control<QPushButton>(window, "openFolder");
  auto &tree = control<QTreeWidget>(window, "callTree");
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
  require(depth.minimum() == 1 && depth.maximum() == 16, "Depth limits differ from native limits");
  select(file, QStringLiteral("catalog/card.py"));
  select(function, QStringLiteral("no_parameters"));
  require(!run.isEnabled() && parameter.count() == 0, "Parameterless function left trace enabled");
  select(function, QStringLiteral("browse"));
  select(parameter, QStringLiteral("label"));
  depth.setValue(4);

  QTest::mouseClick(&run, Qt::LeftButton);
  require(!run.isEnabled() && !file.isEnabled(), "Tracing did not disable input");
  waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Trace tree did not render");
  require(tree.topLevelItemCount() == 1, "Trace tree did not group by origin");
  auto *origin = tree.topLevelItem(0);
  require(origin->text(0) == QStringLiteral("browse(label)") && origin->childCount() == 2,
          "Origin or branch count differs");
  auto *render = origin->child(0);
  auto *store = origin->child(1);
  require(render->text(0) == QStringLiteral("render(title)") && render->childCount() == 1,
          "Render branch is missing");
  require(store->text(0) == QStringLiteral("store(text)") && store->childCount() == 1,
          "Store branch is missing");
  auto *present = render->child(0);
  require(present->text(0) == QStringLiteral("present(value)") && present->childCount() == 1,
          "Second hop is missing");
  require(present->child(0)->text(2) == QStringLiteral("Cycle") &&
              present->child(0)->childCount() == 0 &&
              store->child(0)->text(2) == QStringLiteral("Unresolved") &&
              store->child(0)->childCount() == 0,
          "Stopped routes should appear as distinct leaves");
  require(render->toolTip(0).contains(QStringLiteral("argument 1: title")),
          "Argument evidence is missing");

  auto &expand = control<QPushButton>(window, "expandTree");
  auto &collapse = control<QPushButton>(window, "collapseTree");
  QTest::mouseClick(&collapse, Qt::LeftButton);
  require(!origin->isExpanded(), "Collapse did not change the widget tree");
  QTest::mouseClick(&expand, Qt::LeftButton);
  require(origin->isExpanded() && render->isExpanded(), "Expand did not expose nested branches");
  chooseNode(tree, present);
  require(location.text() == QStringLiteral("renderer.py:5:5"),
          "Inspector lost call-site location");
  require(source.toPlainText().contains(QStringLiteral("present(caption)")) &&
              source.isReadOnly() && !source.extraSelections().isEmpty() &&
              source.textCursor().blockNumber() == 4,
          "Inspector did not render and highlight the call-site source");
  require(details.toPlainText().contains(QStringLiteral("caption")) &&
              details.toPlainText().contains(QStringLiteral("preview.py:3")) &&
              details.toPlainText().contains(QStringLiteral("catalog/card.py:6:5")),
          "Inspector lost alias, target or breadcrumb evidence");
  QApplication::clipboard()->clear();
  QTest::keyClick(&tree, Qt::Key_C, Qt::ControlModifier);
  waitFor(
      [] { return QApplication::clipboard()->text().contains(QStringLiteral("renderer.py:5:5")); },
      "Copy shortcut omitted the selected call-site location");
  verifyLayout(window, {960, 620}, images);
  verifyLayout(window, {1440, 900}, images);
  std::cout << "B: Qt tree grouped the same five edges under one origin. One node click revealed "
               "argument, alias, target, breadcrumbs and the highlighted source line.\n";

  depth.setValue(1);
  require(!tree.isVisible() && tree.topLevelItemCount() == 0, "Depth change left stale results");
  run.setFocus();
  QTest::keyClick(&run, Qt::Key_Return, Qt::ControlModifier);
  waitFor([&] { return run.isEnabled() && tree.isVisible(); },
          "Keyboard trace shortcut did not run");
  origin = tree.topLevelItem(0);
  require(origin && origin->childCount() == 2 && origin->child(0)->childCount() == 0,
          "Depth-one trace exposed deeper nodes");
  require(origin->child(0)->text(2).contains(QStringLiteral("limit"), Qt::CaseInsensitive),
          "Depth-one trace omitted its stop reason");

  select(parameter, QStringLiteral("spare"));
  require(tree.topLevelItemCount() == 0, "Parameter change left stale results");
  QTest::mouseClick(&run, Qt::LeftButton);
  waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Empty trace did not finish");
  require(tree.topLevelItem(0) && tree.topLevelItem(0)->childCount() == 0 &&
              status.text().contains(QStringLiteral("No matching call")),
          "Empty trace did not present a meaningful status");

  const auto trace = [&] {
    QTest::mouseClick(&run, Qt::LeftButton);
    waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Additional trace did not finish");
    auto *result = tree.topLevelItem(0);
    require(result != nullptr, "Trace lost its origin");
    return result;
  };
  const auto onlyCall = [&] {
    auto *result = trace();
    require(result->childCount() == 1, "Trace should contain exactly one call");
    return result->child(0)->text(0);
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
  auto *unicode = trace();
  require(unicode->text(0) == QStringLiteral("témoin(prénom)") && unicode->childCount() == 1,
          "Unicode file, function or parameter was not retained");
  chooseNode(tree, unicode->child(0));
  require(source.textCursor().positionInBlock() == QStringLiteral("    é = prénom; ").size() &&
              source.toPlainText().contains(QStringLiteral("note(é)")),
          "UTF-8 byte column did not map to the correct Qt character position");

  select(file, QStringLiteral("catalog/card.py"));
  depth.setValue(4);
  origin = trace();
  render = origin->child(0);
  require(render && render->childCount() == 1, "Reloaded branch lost its child");
  present = render->child(0);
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
  require(tree.isVisible() && tree.topLevelItemCount() == 1 && run.isEnabled(),
          "Failed reopen discarded the previous usable session");
  window.openWorkspace(root);
  waitFor([&] { return status.text().startsWith(QStringLiteral("Index ready")); },
          "Reopening changed sources did not finish");
  select(file, QStringLiteral("catalog/card.py"));
  origin = trace();
  render = origin->child(0);
  require(render && render->childCount() == 1, "Fresh index lost the render branch");
  chooseNode(tree, render->child(0));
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
      << "Qt checks passed for empty/error/warnings, live control state, selection, depth, "
         "expansion, keyboard shortcuts, copy, evidence, both layouts, same-line definitions, "
         "short/Unicode paths, and changed source previews.\n";
}

struct SlowIndexState {
  std::atomic_bool started{false};
  std::atomic_bool finished{false};
  std::mutex mutex;
  std::condition_variable released;
  bool mayFinish = false;
};

class StressBackend : public sq::gui::Backend {
public:
  explicit StressBackend(std::shared_ptr<SlowIndexState> slow = {}) : slow_(std::move(slow)) {}

  sq::gui::Workspace index(const QString &directory) override {
    if (slow_) {
      std::unique_lock lock(slow_->mutex);
      slow_->started = true;
      if (!slow_->released.wait_for(lock, std::chrono::seconds(5), [this] { return slow_->mayFinish; })) {
        throw sq::QueryError("Timed out waiting for fixture close");
      }
      slow_->finished = true;
    }
    const sq::gui::Parameter parameter{QStringLiteral("name"), QStringLiteral("available"),
                                       location_, 1};
    const sq::gui::Function function{QStringLiteral("available"), location_, {parameter}};
    const sq::gui::File file{QStringLiteral("a.py"), QStringLiteral("python"), {function}, {}};
    return {directory, {file}, {}};
  }

  sq::gui::TraceResult trace(const sq::gui::Parameter &parameter, int) override {
    sq::gui::TraceResult result;
    result.root.name = parameter.function;
    result.root.location = location_;
    result.limited = true;
    for (int branch = 0; branch < 8; ++branch) {
      sq::gui::TraceNode group;
      group.name = QStringLiteral("Branch %1").arg(branch);
      group.location = location_;
      for (int leaf = 0; leaf < 140; ++leaf) {
        sq::gui::TraceNode node;
        node.name = QStringLiteral("Leaf %1").arg(leaf);
        node.location = location_;
        group.children.push_back(std::move(node));
      }
      result.root.children.push_back(std::move(group));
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
    auto &tree = control<QTreeWidget>(window, "callTree");
    waitFor([&] { return run.isEnabled() && tree.isVisible(); }, "Large tree did not render");
    const auto *root = tree.topLevelItem(0);
    require(root && root->childCount() == 8 &&
                control<QLabel>(window, "statusMessage").text().contains(QStringLiteral("limited")),
            "Large tree lost branches or its limit notice");
    for (int branch = 0; branch < root->childCount(); ++branch) {
      require(root->child(branch)->childCount() == 140, "Large tree silently omitted nodes");
    }
  }

  auto slow = std::make_shared<SlowIndexState>();
  auto closing = std::make_unique<sq::gui::Window>(std::make_unique<StressBackend>(slow));
  closing->show();
  closing->openWorkspace(directory);
  waitFor([&] { return slow->started.load(); }, "Index worker did not start");
  require(!slow->finished.load(), "Index worker was already idle at close");
  closing->close();
  {
    const std::lock_guard lock(slow->mutex);
    slow->mayFinish = true;
  }
  slow->released.notify_all();
  closing.reset();
  QApplication::processEvents();
  require(slow->finished.load(), "Window destruction did not finish the in-progress worker job");
  std::cout << "Qt stress checks passed for 1,128 trace nodes and for closing during indexing.\n";
}

void verifyUnicodePositions() {
  QTemporaryDir fixture;
  require(fixture.isValid(), "Could not create Unicode preview fixture");
  const QDir root(fixture.path());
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
  auto &tree = control<QTreeWidget>(window, "callTree");
  auto &source = control<QPlainTextEdit>(window, "sourcePreview");
  auto &location = control<QLabel>(window, "sourceLocation");
  waitFor([&] { return run.isEnabled() && file.count() == 2; },
          "Could not index Unicode preview fixtures");

  const auto traceFile = [&](const QString &path) {
    select(file, path);
    QTest::mouseClick(&run, Qt::LeftButton);
    waitFor([&] { return run.isEnabled() && tree.isVisible() && tree.topLevelItemCount() == 1; },
            "Unicode preview trace did not render");
    auto *origin = tree.topLevelItem(0);
    require(origin->childCount() == 1, "Unicode preview trace lost its call");
    return origin;
  };
  const auto pointsAt = [&](const QString &text) {
    auto cursor = source.textCursor();
    return cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor,
                               static_cast<int>(text.size())) &&
           cursor.selectedText() == text;
  };

  auto *origin = traceFile(QStringLiteral("bom.js"));
  require(location.text() == QStringLiteral("bom.js:1:4") &&
              source.textCursor().blockNumber() == 0 && pointsAt(QStringLiteral("function")),
          "UTF-8 BOM displaced the definition highlight");
  chooseNode(tree, origin->child(0));
  require(location.text() == QStringLiteral("bom.js:1:26") &&
              pointsAt(QStringLiteral("note(name)")),
          "UTF-8 BOM displaced a call on the first line");

  origin = traceFile(QStringLiteral("paragraph.js"));
  chooseNode(tree, origin->child(0));
  require(location.text() == QStringLiteral("paragraph.js:2:29") &&
              source.textCursor().blockNumber() == 1 && source.blockCount() == 4 &&
              pointsAt(QStringLiteral("note(name)")),
          "U+2029 introduced a preview line or displaced the call highlight");

  std::cout << "Qt Unicode preview checks passed for BOM definitions and calls and U+2029.\n";
}

struct ReaderGate {
  std::atomic<bool> holdNext{false};
  std::atomic<bool> failNextIndex{false};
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

private:
  std::shared_ptr<const sq::gui::QuerySnapshot> snapshot_;
  ReaderGate &gate_;
};

class HoldingBackend final : public sq::gui::Backend {
public:
  explicit HoldingBackend(ReaderGate &gate) : gate_(gate), native_(sq::gui::makeBackend()) {}

  sq::gui::Workspace index(const QString &directory) override {
    if (gate_.failNextIndex.exchange(false)) throw sq::QueryError("Fixture reload failed");
    return native_->index(directory);
  }
  sq::gui::TraceResult trace(const sq::gui::Parameter &parameter, int depth) override {
    return native_->trace(parameter, depth);
  }
  std::shared_ptr<const sq::gui::QuerySnapshot> snapshot() const override {
    const auto snapshot = native_->snapshot();
    return snapshot ? std::make_shared<HeldSnapshot>(snapshot, gate_) : nullptr;
  }

private:
  ReaderGate &gate_;
  std::unique_ptr<sq::gui::Backend> native_;
};

void verifyQueryWorkspace(const QString &binary, const QString &root, const QString &images) {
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
  auto &tree = control<QTreeWidget>(window, "queryTree");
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
  request = submit(QStringLiteral("TRACE PARAMETER 'label' IN 'browse' FILE 'catalog/card.py' DEPTH 4;"));
  finish(request, 1);
  require(tree.isVisible() && tree.topLevelItem(0)->childCount() == 2 &&
          tree.topLevelItem(0)->text(0) == QStringLiteral("browse(label)"), "Workspace trace lost branch topology");
  tree.setCurrentItem(tree.topLevelItem(0)->child(0));
  require(sourceLocation.text() == QStringLiteral("catalog/card.py:6:5"), "Tree did not preview the call site");
  control<QComboBox>(window, "queryTraceFormat").setCurrentIndex(1);
  require(model->rowCount() == 5, "Classic view lost trace evidence");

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

class AmbiguousEventSnapshot final : public sq::gui::QuerySnapshot {
public:
  AmbiguousEventSnapshot() : engine_(std::vector<sq::SourceFile>{source()}) {}

  std::unique_ptr<sq::QueryEngine> reader() const override { return engine_.reader(); }

private:
  static sq::SourceFile source() {
    sq::Function definition;
    definition.name = "duplicate_coordinates";
    definition.line = definition.column = definition.end_line = 1;
    definition.parameters = {{"alpha", 1, 1, 16}, {"beta", 2, 1, 16}, {"alpha", 3, 1, 16}};
    return {"same.js", "javascript", {std::move(definition)}, false, {}, {}};
  }

  sq::QueryEngine engine_;
};

class AmbiguousEventBackend final : public sq::gui::Backend {
public:
  sq::gui::Workspace index(const QString &path) override {
    return {path, {{QStringLiteral("same.js"), QStringLiteral("javascript"), {}, {}}},
            {}, 1, {1, 0, 0}};
  }

  sq::gui::TraceResult trace(const sq::gui::Parameter &, int) override { return {}; }

  std::shared_ptr<const sq::gui::QuerySnapshot> snapshot() const override {
    return std::make_shared<AmbiguousEventSnapshot>();
  }
};

QTreeWidgetItem *pickEvents(sq::gui::Window &window, const QString &path, int line) {
  QTimer::singleShot(0, &window, [&] {
    auto &file = control<QComboBox>(window, "eventFile");
    auto &submit = control<QPushButton>(window, "runEventPicker");
    file.setEditText(QStringLiteral("unindexed.js"));
    require(!submit.isEnabled(), "Event picker accepted a path outside the index");
    file.setEditText(path);
    control<QSpinBox>(window, "eventLine").setValue(line);
    submit.click();
  });
  control<QPushButton>(window, "findEvents").click();
  auto *request = control<QTreeWidget>(window, "queryHistory").topLevelItem(0);
  require(request, "No event request was submitted");
  waitFor([&] { return request->childCount() == 1; }, "Event request did not finish");
  return request;
}

void verifyEventPicker(const QString &binary, const QString &images) {
  QTemporaryDir fixture;
  require(fixture.isValid(), "Could not create the event fixture");
  const auto contents = QByteArray("export function badge(title) {\n"
      "  const café = title; const card = café;\n"
      "  show(card);\n  return card;\n}\nfunction show(text) {\n  return text;\n}\n");
  const QDir root(fixture.path());
  write(root, "badges.js", contents);
  write(root, "badge%1's.js", contents);
  write(root, "badge copy.js", contents);
  write(root, "badge copy.js", "function ordinarySpace() {}\n");
  write(root, "tab\tbadge.js", contents);
  write(root, "nested.js", "function page(name) { render(label(\n    name\n  )); }\n"
                           "function label(x) { return x; }\n");
  write(root, "same.js", "function same(alpha, beta) {}\n");

  sq::gui::Window window(sq::gui::makeBackend());
  window.show();
  auto &tabs = control<QTabWidget>(window, "workspaceTabs");
  tabs.setCurrentWidget(&control<QWidget>(window, "queryWorkspace"));
  window.openWorkspace(fixture.path());
  auto &finder = control<QPushButton>(window, "findEvents");
  waitFor([&] { return finder.isEnabled(); }, "Event picker did not become active");
  auto &table = control<QTableView>(window, "queryResults");
  auto &editor = control<QPlainTextEdit>(window, "queryEditor");
  auto &source = control<QPlainTextEdit>(window, "querySourcePreview");
  auto &location = control<QLabel>(window, "querySourceLocation");
  auto &start = control<QPushButton>(window, "useEventStart");
  auto &destination = control<QPushButton>(window, "useEventDestination");
  auto &history = control<QTreeWidget>(window, "queryHistory");
  auto &run = control<QPushButton>(window, "runQuery");
  auto *model = table.model();
  const auto value = [&](int row, int column) { return model->index(row, column).data(Qt::UserRole + 2); };

  auto *events = pickEvents(window, QStringLiteral("badges.js"), 2);
  require(events->text(1) == QStringLiteral("Done") && model->rowCount() == 2 && model->columnCount() == 9,
          "Event picker did not return two native event rows");
  require(value(0, 2).toInt() == 9 && value(0, 5).toString() == QStringLiteral("café") &&
          value(1, 2).toInt() == 30 && value(1, 5).toString() == QStringLiteral("card"),
          "Event picker changed event symbols or multibyte coordinates");
  table.setCurrentIndex(model->index(1, 5));
  auto cursor = source.textCursor();
  require(location.text() == QStringLiteral("badges.js:2:30") && cursor.blockNumber() == 1 &&
          cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 4) &&
          cursor.selectedText() == QStringLiteral("card"), "Event source cursor moved to the wrong column");
  require(start.isEnabled() && !destination.isEnabled(), "Event actions did not reflect a pending start");
  start.click();
  require(editor.toPlainText() == QStringLiteral("LIFECYCLE FROM 'badges.js' LINE 2 COLUMN 30;"),
          "Selecting an event did not load the original native snippet");
  if (!images.isEmpty()) {
    window.resize(960, 620);
    QTest::qWait(20);
    require(window.size() == QSize(960, 620) && finder.isVisible() && start.isVisible() && destination.isVisible(),
            "Event controls did not fit the minimum workspace");
    require(window.grab().save(QDir(images).filePath(QStringLiteral("sourcequery-event-picker.png"))),
            "Could not capture the event picker");
  }

  const auto draft = editor.toPlainText();
  pickEvents(window, QStringLiteral("badges.js"), 4);
  require(editor.toPlainText() == draft && model->rowCount() == 1 && destination.isEnabled(),
          "Finding a destination replaced the pending lifecycle draft");
  destination.click();
  const auto walk = QStringLiteral("LIFECYCLE FROM 'badges.js' LINE 2 COLUMN 30 TO 'badges.js' LINE 4 COLUMN 3;");
  require(editor.toPlainText() == walk, "Destination action did not preserve the byte coordinates");
  run.click();
  auto *walkRequest = history.topLevelItem(0);
  waitFor([&] { return walkRequest->childCount() == 1; }, "Composed lifecycle query did not finish");
  QProcess native;
  native.start(binary, {fixture.path(), QStringLiteral("-q"), walk});
  require(native.waitForFinished(5000) && native.exitCode() == 0, "CLI could not run the picker-generated query");
  const auto cliRows = native.readAllStandardOutput().trimmed().split('\n');
  require(model->rowCount() > 0 && model->rowCount() == cliRows.size() - 2,
          "The picker-generated query did not match native CLI results");

  pickEvents(window, QStringLiteral("badge%1's.js"), 2);
  table.setCurrentIndex(model->index(1, 5));
  start.click();
  require(editor.toPlainText() == QStringLiteral("LIFECYCLE FROM 'badge%1''s.js' LINE 2 COLUMN 30;"),
          "Event picker lost quoting from the native snippet");
  auto &reload = control<QPushButton>(window, "reloadWorkspace");
  reload.click();
  waitFor([&] { return reload.isEnabled(); }, "Event fixture did not reload");
  require(model->rowCount() == 2 && !start.isEnabled() && !destination.isEnabled(),
          "An earlier index generation still offered lifecycle actions");
  pickEvents(window, QStringLiteral("badges.js"), 5);
  require(model->rowCount() == 0 && !start.isEnabled() && !destination.isEnabled(),
          "A line with no anchors offered a lifecycle action");

  const auto nbspPath = QStringLiteral("badge\u00a0copy.js");
  pickEvents(window, nbspPath, 2);
  table.setCurrentIndex(model->index(1, 5));
  start.click();
  require(editor.document()->toRawText().contains(nbspPath) && destination.isEnabled(),
          "A non-breaking space in a ready file path was changed before choosing a destination");
  pickEvents(window, nbspPath, 4);
  require(destination.isEnabled(), "Non-breaking-space path invalidated the original start draft");
  destination.click();
  const auto nbspWalk = editor.document()->toRawText();
  require(nbspWalk.count(nbspPath) == 2, "A non-breaking-space path was changed while appending a destination");
  editor.selectAll();
  run.click();
  auto *nbspRequest = history.topLevelItem(0);
  waitFor([&] { return nbspRequest->childCount() == 1; }, "Non-breaking-space path query did not finish");
  require(nbspRequest->child(0)->text(1) == QStringLiteral("ok") && model->rowCount() > 0 &&
              location.text().startsWith(nbspPath),
          "Running the selected query used the ordinary-space decoy path");

  pickEvents(window, QStringLiteral("tab\tbadge.js"), 2);
  require(model->rowCount() == 2 && value(0, 0).toString() == QStringLiteral("tab\tbadge.js") &&
          value(0, 7).toString() == QStringLiteral("unavailable") && !start.isEnabled() &&
          control<QPushButton>(window, "queryOpenSource").isEnabled(),
          "A file name with control characters must retain source navigation without offering a snippet");
  pickEvents(window, QStringLiteral("nested.js"), 1);
  int ready = -1;
  int unavailable = -1;
  for (int row = 0; row < model->rowCount(); ++row) {
    if (value(row, 2).toInt() != 30) continue;
    if (value(row, 7).toString() == QStringLiteral("ready")) ready = row;
    if (value(row, 7).toString() == QStringLiteral("unavailable")) unavailable = row;
  }
  require(ready >= 0 && unavailable >= 0 && value(unavailable, 5).toString().contains(u'\n'),
          "Multiline anchor did not retain its typed symbol alongside the ready event");
  table.setCurrentIndex(model->index(unavailable, 5));
  require(!start.isEnabled(), "Multiline anchor offered a snippet");
  table.setCurrentIndex(model->index(ready, 5));
  require(start.isEnabled(), "Ready event at the same coordinate disappeared");

  sq::gui::Window ambiguous(std::make_unique<AmbiguousEventBackend>());
  ambiguous.show();
  control<QTabWidget>(ambiguous, "workspaceTabs").setCurrentWidget(&control<QWidget>(ambiguous, "queryWorkspace"));
  ambiguous.openWorkspace(fixture.path());
  waitFor([&] { return control<QPushButton>(ambiguous, "findEvents").isEnabled(); },
          "Ambiguous fixture did not index");
  pickEvents(ambiguous, QStringLiteral("same.js"), 1);
  auto &duplicates = control<QTableView>(ambiguous, "queryResults");
  auto &duplicateStart = control<QPushButton>(ambiguous, "useEventStart");
  require(duplicates.model()->rowCount() == 3 && !duplicateStart.isEnabled() &&
          control<QPushButton>(ambiguous, "queryOpenSource").isEnabled(),
          "Ambiguous event should remain inspectable without offering a snippet");
  duplicates.setCurrentIndex(duplicates.model()->index(1, 5));
  require(duplicateStart.isEnabled(), "Symbol-specific event did not expose its snippet");
  duplicateStart.click();
  require(control<QPlainTextEdit>(ambiguous, "queryEditor").toPlainText() ==
              QStringLiteral("LIFECYCLE FROM 'same.js' LINE 1 COLUMN 16 SYMBOL 'beta';"),
          "Picker did not preserve the required native symbol selector");
  std::cout << "Desktop event picker passed CLI parity, UTF-8 exact coordinates, quoted and control-character paths, empty lines, ambiguity and generation changes.\n";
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
    verifyUnicodePositions();
    verifyWidgets(fixture.path(), images);
    verifyStress(fixture.path());
    verifyQueryWorkspace(args.at(1), fixture.path(), images);
    verifyEventPicker(args.at(1), images);
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "GUI A/B failed: " << error.what() << '\n';
    return 1;
  }
}
