#pragma once

#include "backend.hpp"

#include <QStringList>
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
class QTreeWidget;
class QTreeWidgetItem;

namespace sq::gui {

class ResultModel;

class QueryWorkspace final : public QWidget {
public:
  using SourceCallback = std::function<void(Location, std::uint64_t)>;

  explicit QueryWorkspace(QWidget *preview, SourceCallback openSource,
                          std::function<void()> reload, QWidget *parent = nullptr);
  ~QueryWorkspace() override;

  void setSnapshot(const Workspace &workspace, std::shared_ptr<const QuerySnapshot> snapshot);
  void focusEditor();
  void runEditor();

private:
  using Clock = std::chrono::steady_clock;
  struct Statement;
  struct Request;

  void openScript();
  void buildQuery();
  void findEvents();
  void useEvent(bool destination);
  [[nodiscard]] QString currentEventCommand() const;
  void configureBindings();
  void showText(const QString &title, const QString &text);
  void showGuide();
  void updateControls();
  void launch(QString script, QString title, int jobs);
  void renderRequest(QTreeWidgetItem *item);
  void openSelectedLocation(bool target = false);
  void populateTrace(const Result &result);
  [[nodiscard]] Location selectedLocation(const Result &result, bool target) const;
  void copySelectedCells();
  void copyRequestStatus();
  void finish(std::uint64_t id, std::vector<Statement> statements, double queueMs, double runMs);

  QThreadPool workers_;
  Bindings bindings_;
  std::uint64_t nextId_ = 1;
  std::uint64_t generation_ = 0;
  PackCoverage coverage_;
  QStringList indexedPaths_;
  QString lastEventPath_;
  int lastEventLine_ = 1;
  QString lifecycleStart_;
  std::uint64_t lifecycleStartGeneration_ = 0;
  bool displayingEvents_ = false;
  int running_ = 0;
  std::shared_ptr<const QuerySnapshot> snapshot_;
  std::vector<std::unique_ptr<Request>> requests_;
  SourceCallback openSource_;
  std::function<void()> reload_;
  QPlainTextEdit *editor_ = nullptr;
  QTreeWidget *traceTree_ = nullptr;
  QPlainTextEdit *notice_ = nullptr;
  QLabel *generationLabel_ = nullptr;
  QLabel *resultStatus_ = nullptr;
  QComboBox *format_ = nullptr;
  QSpinBox *jobs_ = nullptr;
  QCheckBox *continueOnError_ = nullptr;
  QCheckBox *strict_ = nullptr;
  QPushButton *run_ = nullptr;
  QPushButton *bindingsButton_ = nullptr;
  QPushButton *findEventsButton_ = nullptr;
  QPushButton *useStartButton_ = nullptr;
  QPushButton *useDestinationButton_ = nullptr;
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
