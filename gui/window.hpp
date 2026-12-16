#pragma once

#include "backend.hpp"

#include <QMainWindow>
#include <QThread>

#include <memory>
#include <vector>

class QCloseEvent;
class QComboBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;
class QTextBrowser;
class QWidget;
class QShortcut;
class QTabWidget;

namespace sq::gui {

class SourceView;
class QueryWorkspace;
class RepositoryExplorer;
class CallGraph;

class Window final : public QMainWindow {
public:
  explicit Window(std::unique_ptr<Backend> backend, QWidget *parent = nullptr);
  ~Window() override;

  void openWorkspace(const QString &path);

protected:
  void closeEvent(QCloseEvent *event) override;

private:
  void buildUi();
  void chooseFolder();
  void cancelIndex();
  void finishIndex();
  void populateFiles();
  void populateFunctions();
  void populateParameters();
  void invalidateTrace();
  void runTrace();
  void showTrace(TraceResult result);
  QTreeWidgetItem *addNode(QTreeWidgetItem *parent, const TraceNode &node);
  void inspectNode(const QTreeWidgetItem *item);
  void clearInspector();
  void showSource(const Location &location);
  void showSource(SourceView &view, QLabel &label, const Location &location);
  void copySelection() const;
  void setBusy(bool busy);
  void updateActions();
  void setStatus(const QString &message, bool warning = false);
  void showTreeMessage(const QString &title, const QString &message, bool offerFolder = false);

  std::unique_ptr<Backend> backend_;
  QThread workerThread_;
  QObject *worker_ = nullptr;
  Workspace workspace_;
  TraceResult trace_;
  std::vector<const TraceNode *> visibleNodes_;
  bool busy_ = false;
  std::shared_ptr<IndexCancellation> indexCancellation_;

  QLabel *workspaceLabel_ = nullptr;
  QPushButton *openButton_ = nullptr;
  QPushButton *reloadButton_ = nullptr;
  QPushButton *cancelIndexButton_ = nullptr;
  QTabWidget *workspaceTabs_ = nullptr;
  QueryWorkspace *queryWorkspace_ = nullptr;
  RepositoryExplorer *repository_ = nullptr;
  CallGraph *graph_ = nullptr;
  SourceView *repositorySource_ = nullptr;
  QLabel *repositoryLocation_ = nullptr;
  QComboBox *fileBox_ = nullptr;
  QComboBox *functionBox_ = nullptr;
  QComboBox *parameterBox_ = nullptr;
  QPushButton *runButton_ = nullptr;
  QLabel *treeCount_ = nullptr;
  QPushButton *expandButton_ = nullptr;
  QPushButton *collapseButton_ = nullptr;
  QShortcut *openShortcut_ = nullptr;
  QShortcut *traceShortcut_ = nullptr;
  QShortcut *copyShortcut_ = nullptr;
  QStackedWidget *treeStack_ = nullptr;
  QTreeWidget *tree_ = nullptr;
  QWidget *treeMessage_ = nullptr;
  QLabel *treeMessageTitle_ = nullptr;
  QLabel *treeMessageBody_ = nullptr;
  QPushButton *treeMessageButton_ = nullptr;
  QLabel *inspectTitle_ = nullptr;
  QLabel *inspectKind_ = nullptr;
  QTextBrowser *inspectDetails_ = nullptr;
  QLabel *sourceLocation_ = nullptr;
  SourceView *sourceView_ = nullptr;
  QLabel *statusDot_ = nullptr;
  QLabel *statusMessage_ = nullptr;
  QLabel *statusFiles_ = nullptr;
  QPushButton *warningButton_ = nullptr;
};

QSpinBox *makeStepper();
void applyAppearance();

} // namespace sq::gui
