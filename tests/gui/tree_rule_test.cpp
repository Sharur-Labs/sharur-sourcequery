#include "window.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

template <typename Widget> Widget &control(sq::gui::Window &window, const char *name) {
  auto *widget = window.findChild<Widget *>(QString::fromLatin1(name));
  require(widget != nullptr, name);
  return *widget;
}

void write(const QString &directory, const QString &path, const QByteArray &contents) {
  QFile file(QDir(directory).filePath(path));
  require(file.open(QIODevice::WriteOnly), "Could not create rule fixture");
  require(file.write(contents) == contents.size(), "Could not write rule fixture");
}

void verifyRule() {
  QTemporaryDir fixture;
  require(fixture.isValid(), "Could not create source project");
  const auto path = QStringLiteral("compose%1's\u00a0demo.js");
  const auto ruleId = QStringLiteral("forward%1's\u00a0rule");
  const auto message = QStringLiteral("Inspect l'argument %1\u00a0next");
  write(fixture.path(), path,
        "function greet(name) {\n"
        "    return wrap(name) + wrap(name);\n"
        "}\n"
        "function wrap(value) {\n"
        "    return show(value);\n"
        "}\n"
        "function show(text) {\n"
        "    return text;\n"
        "}\n");
  write(fixture.path(), QStringLiteral("compose%1's demo.js"), "function other(value) { return value; }\n");

  sq::gui::Window window(sq::gui::makeBackend());
  window.resize(960, 620);
  window.show();
  control<QTabWidget>(window, "workspaceTabs").setCurrentWidget(&control<QWidget>(window, "queryWorkspace"));
  window.openWorkspace(fixture.path());
  auto &reload = control<QPushButton>(window, "reloadWorkspace");
  require(QTest::qWaitFor([&] { return reload.isEnabled(); }, 5000), "Rule fixture did not index");
  auto &editor = control<QPlainTextEdit>(window, "queryEditor");
  auto &builder = control<QPushButton>(window, "treeRuleBuilder");
  auto &history = control<QTreeWidget>(window, "queryHistory");
  auto &results = control<QTableView>(window, "queryResults");
  require(window.size() == QSize(960, 620) && builder.isVisible(), "Rule builder does not fit the desktop viewport");

  QTimer::singleShot(0, &window, [&] {
    auto &load = control<QPushButton>(window, "loadTreeRule");
    require(!load.isEnabled(), "Incomplete rule could be loaded");
    control<QLineEdit>(window, "treeRuleId").setText(ruleId);
    control<QLineEdit>(window, "treeRuleParameter").setText(QStringLiteral("name"));
    control<QLineEdit>(window, "treeRuleFunction").setText(QStringLiteral("greet"));
    control<QLineEdit>(window, "treeRuleFile").setText(path);
    auto &messageField = control<QLineEdit>(window, "treeRuleMessage");
    messageField.setText(QString(513, u'é'));
    require(!load.isEnabled(), "Message exceeded the native UTF-8 byte limit");
    messageField.setText(message);
    control<QComboBox>(window, "treeRuleMode").setCurrentIndex(2);
    auto &hop = control<QSpinBox>(window, "treeRuleHopThreshold");
    auto &fanout = control<QSpinBox>(window, "treeRuleFanoutThreshold");
    require(hop.minimum() == 1 && hop.maximum() == 16 && fanout.minimum() == 1 && fanout.maximum() == 1'000'000,
            "Rule threshold limits differ from native parser");
    control<QComboBox>(window, "treeRuleFanoutComparison").setCurrentText(QStringLiteral("="));
    fanout.setValue(1);
    load.click();
  });
  builder.click();
  const auto expected = QStringLiteral("RULE 'forward%1''s\u00a0rule' WHEN HOP >= 2 AND FANOUT = 1 "
      "EMIT 'Inspect l''argument %1\u00a0next' ON TRACE PARAMETER 'name' IN 'greet' "
      "FILE 'compose%1''s\u00a0demo.js' DEPTH 4;");
  require(editor.document()->toRawText() == expected && history.topLevelItemCount() == 0,
          "The builder changed exact literals or ran the draft automatically");
  // Restore activation before sending a shortcut after the modal builder closes offscreen.
  window.activateWindow();
  editor.setFocus();
  require(QTest::qWaitFor([&] { return editor.hasFocus(); }, 5000), "Rule editor did not receive keyboard focus");
  editor.selectAll();
  QTest::keyClick(&editor, Qt::Key_Return, Qt::ControlModifier);
  require(QTest::qWaitFor([&] {
    return history.topLevelItemCount() == 1 && history.topLevelItem(0)->childCount() == 1;
  }, 5000), "Rule request did not finish");
  require(history.topLevelItem(0)->child(0)->text(1) == QStringLiteral("ok"), "Rule request failed");
  const auto *model = results.model();
  const QStringList columns{QStringLiteral("rule_id"), QStringLiteral("path"), QStringLiteral("line"),
                           QStringLiteral("column"), QStringLiteral("snippet"), QStringLiteral("message"),
                           QStringLiteral("hop"), QStringLiteral("fanout"), QStringLiteral("breadcrumbs")};
  require(model->columnCount() == columns.size() && model->rowCount() == 2, "Rule result table was not rendered");
  for (int column = 0; column < model->columnCount(); ++column) {
    require(model->headerData(column, Qt::Horizontal).toString() == columns.at(column), "Rule result column changed");
  }
  const auto cell = [&](int column) { return model->index(0, column).data(Qt::UserRole + 2); };
  require(cell(0).toString() == ruleId && cell(1).toString() == path && cell(2).toInt() == 5 &&
              cell(3).toInt() == 17 && cell(5).toString() == message && cell(6).toInt() == 2 && cell(7).toInt() == 1,
          "Rule output changed literal text, route counts or its argument location");
  require(!cell(8).toString().isEmpty() && cell(8).toString() != model->index(1, 8).data(Qt::UserRole + 2).toString(),
          "Two paths to the same argument lost their distinct breadcrumbs");
  control<QPushButton>(window, "queryOpenSource").click();
  auto &source = control<QPlainTextEdit>(window, "querySourcePreview");
  auto cursor = source.textCursor();
  require(control<QLabel>(window, "querySourceLocation").text() == path + QStringLiteral(":5:17") &&
              cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, 5) &&
              cursor.selectedText() == QStringLiteral("value"), "Rule result did not jump to its argument byte column");

  QTimer::singleShot(0, &window, [&] {
    control<QLineEdit>(window, "treeRuleId").setText(QStringLiteral("wide"));
    control<QLineEdit>(window, "treeRuleMessage").setText(QStringLiteral("Inspect siblings"));
    control<QLineEdit>(window, "treeRuleParameter").setText(QStringLiteral("name"));
    control<QComboBox>(window, "treeRuleMode").setCurrentIndex(1);
    control<QComboBox>(window, "treeRuleFanoutComparison").setCurrentText(QStringLiteral("<="));
    control<QPushButton>(window, "loadTreeRule").click();
  });
  builder.click();
  require(editor.document()->toRawText() == QStringLiteral(
              "RULE 'wide' WHEN FANOUT <= 2 EMIT 'Inspect siblings' ON TRACE PARAMETER 'name' DEPTH 4;"),
          "Fanout-only rule must omit unselected predicates and optional filters");
}

} // namespace

int main(int argc, char **argv) {
  QApplication app(argc, argv);
  try {
    sq::gui::applyAppearance();
    verifyRule();
    std::cout << "Rule builder preserved UTF-8 literals and opened the matched argument source.\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "Rule builder test failed: " << error.what() << '\n';
    return 1;
  }
}
