#pragma once

#include "backend.hpp"

#include <QThreadPool>
#include <QWidget>

#include <chrono>
#include <functional>
#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTableView;
class QTreeView;
class QTreeWidget;
class QTreeWidgetItem;

namespace sq::gui {

class ResultModel;
class QueryTraceModel;

class QueryWorkspace final : public QWidget {
public:
  using SourceCallback = std::function<void(Location, std::uint64_t)>;

  explicit QueryWorkspace(QWidget *preview, SourceCallback openSource,
                          std::function<void()> reload, QWidget *parent = nullptr);
  ~QueryWorkspace() override;

  void setSnapshot(std::uint64_t generation, PackCoverage coverage,
                   std::shared_ptr<const QuerySnapshot> snapshot);
  void focusEditor();
  void runEditor();

private:
  using Clock = std::chrono::steady_clock;
  struct Statement;
  struct Request;

  void installEditorTools();
  void suggest();
  bool completionPending_ = false;
  void openScript();
  void buildQuery();
  void configureBindings();
  void showText(const QString &title, const QString &text);
  void showGuide();
  void updateControls();
  void launch(QString script, QString title, int jobs);
  void renderRequest(QTreeWidgetItem *item);
  void openSelectedLocation(bool target = false);
  void traceSourceMenu(const QPoint &point);
  [[nodiscard]] Location selectedLocation(const Result &result, bool target) const;
  void copySelectedCells();
  void copyRequestStatus();
  void expireLargeTraces();
  void finish(std::uint64_t id, std::vector<Statement> statements, double queueMs, double runMs);

  QThreadPool workers_;
  Bindings bindings_;
  std::uint64_t nextId_ = 1;
  std::uint64_t generation_ = 0;
  PackCoverage coverage_;
  int running_ = 0;
  std::shared_ptr<const QuerySnapshot> snapshot_;
  std::vector<std::unique_ptr<Request>> requests_;
  SourceCallback openSource_;
  std::function<void()> reload_;
  QPlainTextEdit *editor_ = nullptr;
  QTreeView *traceTree_ = nullptr;
  QueryTraceModel *traceModel_ = nullptr;
  QPlainTextEdit *notice_ = nullptr;
  QLabel *generationLabel_ = nullptr;
  QLabel *resultStatus_ = nullptr;
  QComboBox *format_ = nullptr;
  QSpinBox *jobs_ = nullptr;
  QCheckBox *continueOnError_ = nullptr;
  QCheckBox *strict_ = nullptr;
  QPushButton *run_ = nullptr;
  QPushButton *bindingsButton_ = nullptr;
  QPushButton *sourceButton_ = nullptr;
  QPushButton *copyStatus_ = nullptr;
  QTreeWidget *history_ = nullptr;
  QStackedWidget *output_ = nullptr;
  QTableView *table_ = nullptr;
  ResultModel *model_ = nullptr;
  std::uint64_t displayedGeneration_ = 0;
  QString scriptName_;
};

} // namespace sq::gui
