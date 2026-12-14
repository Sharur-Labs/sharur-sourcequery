#include "query_workspace.hpp"
#include "window.hpp"

#include "../native/cli.hpp"
#include "../native/pack.hpp"

#include <QAbstractTableModel>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableView>
#include <QTextBlock>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace sq::gui {
namespace {
constexpr int maxRequests = 8;
constexpr int maxHistory = 12;
constexpr std::size_t maxRetainedResultBytes = 24 * 1024 * 1024;
constexpr int maxScriptBytes = 1024 * 1024;
constexpr int requestIdRole = Qt::UserRole;
constexpr int statementIndexRole = Qt::UserRole + 1;
constexpr int typedValueRole = Qt::UserRole + 2;
constexpr int sqlTypeRole = Qt::UserRole + 3;
constexpr int traceRowRole = Qt::UserRole + 4;
constexpr int traceOriginRole = Qt::UserRole + 5;
const QString lifecyclePrefix = QStringLiteral("LIFECYCLE FROM ");

QString plain(std::string_view value, std::size_t limit = 300) {
  return QString::fromStdString(detail::display_text(value, limit));
}

QLabel *caption(const QString &text, const QString &name = QStringLiteral("queryPanelTitle")) {
  auto *label = new QLabel(text);
  label->setObjectName(name);
  label->setTextFormat(Qt::PlainText);
  return label;
}

QPushButton *button(const QString &text, const QString &name) {
  auto *result = new QPushButton(text);
  result->setObjectName(name);
  result->setCursor(Qt::PointingHandCursor);
  return result;
}

QFont editorFont() {
  auto font = QFontDatabase::hasFamily(QStringLiteral("IBM Plex Mono"))
                  ? QFont(QStringLiteral("IBM Plex Mono"))
                  : QFontDatabase::systemFont(QFontDatabase::FixedFont);
  font.setPixelSize(13);
  return font;
}

QString typeOf(const Value &value) {
  static const QStringList types{QStringLiteral("NULL"), QStringLiteral("INTEGER"),
                                 QStringLiteral("REAL"), QStringLiteral("TEXT"),
                                 QStringLiteral("BLOB")};
  return types.at(static_cast<qsizetype>(value.index()));
}

QString displayValue(const Value &value, std::size_t limit = 300) {
  if (const auto *text = std::get_if<std::string>(&value)) return plain(*text, limit);
  if (const auto *integer = std::get_if<std::int64_t>(&value)) return QString::number(*integer);
  if (const auto *real = std::get_if<double>(&value)) {
    return QString::number(*real, 'g', std::numeric_limits<double>::max_digits10);
  }
  if (const auto *blob = std::get_if<Blob>(&value)) {
    const QByteArrayView bytes(reinterpret_cast<const char *>(blob->data()),
                               static_cast<qsizetype>(blob->size()));
    const auto count = std::min(bytes.size(), static_cast<qsizetype>(limit / 2));
    return QStringLiteral("X'%1%2'")
        .arg(QString::fromLatin1(QByteArray(bytes.first(count).data(), count).toHex()),
             count < bytes.size() ? QStringLiteral("…") : QString{});
  }
  return QStringLiteral("NULL");
}

QVariant nativeValue(const Value &value) {
  if (const auto *text = std::get_if<std::string>(&value)) return QString::fromStdString(*text);
  if (const auto *integer = std::get_if<std::int64_t>(&value)) return QVariant::fromValue<qlonglong>(*integer);
  if (const auto *real = std::get_if<double>(&value)) return *real;
  if (const auto *blob = std::get_if<Blob>(&value)) {
    return QByteArray(reinterpret_cast<const char *>(blob->data()), static_cast<qsizetype>(blob->size()));
  }
  return {};
}

QString formatDuration(double value) {
  return QStringLiteral("%1 ms").arg(value, 0, 'f', value < 10 ? 1 : 0);
}

QString sqlLiteral(QString value) {
  value.replace(u'\'', QStringLiteral("''"));
  return QStringLiteral("'%1'").arg(value);
}

QString usage(char *option) {
  char name[] = "sourcequery";
  char *argv[]{name, option, nullptr};
  std::istringstream input;
  std::ostringstream output;
  std::ostringstream errors;
  sq::run(2, argv, input, output, errors);
  return QString::fromStdString(output.str());
}

const Value *field(const Result &result, std::size_t row,
                   std::initializer_list<std::string_view> names) {
  for (const auto name : names) {
    const auto found = std::find(result.columns.begin(), result.columns.end(), name);
    if (found == result.columns.end()) continue;
    const auto &value = result.rows.at(row).at(static_cast<std::size_t>(found - result.columns.begin()));
    if (!std::holds_alternative<std::monostate>(value)) return &value;
  }
  return nullptr;
}

Location sourceLocation(const Result &result, std::size_t row, bool target) {
  const auto *pathValue = target ? field(result, row, {"target_path", "origin_path"})
                                 : field(result, row, {"path", "file_path", "file"});
  const auto *path = pathValue ? std::get_if<std::string>(pathValue) : nullptr;
  if (!path || path->empty()) return {};
  const auto number = [&](std::initializer_list<std::string_view> names) {
    const auto *value = field(result, row, names);
    const auto *integer = value ? std::get_if<std::int64_t>(value) : nullptr;
    return integer && *integer > 0 && *integer <= std::numeric_limits<int>::max()
               ? static_cast<int>(*integer)
               : 0;
  };
  int line = target ? number({"target_line", "origin_line"})
                    : number({"call_line", "line", "start_line", "function_line", "definition_line"});
  int column = target ? number({"target_column", "origin_column"})
                      : number({"call_column", "column", "start_column", "function_column", "definition_column"});
  if (!target && result.trace && row < result.trace_rows.size() && result.trace_rows[row].call_column > 0) {
    column = static_cast<int>(result.trace_rows[row].call_column);
  }
  return {QString::fromStdString(*path), line, column};
}
} // namespace

class ResultModel final : public QAbstractTableModel {
public:
  explicit ResultModel(QObject *parent = nullptr) : QAbstractTableModel(parent) {}

  void show(const Result *result) {
    beginResetModel();
    result_ = result;
    endResetModel();
  }

  const Result *result() const { return result_; }

  int rowCount(const QModelIndex &parent = {}) const override {
    return !result_ || parent.isValid() ? 0 : static_cast<int>(result_->rows.size());
  }

  int columnCount(const QModelIndex &parent = {}) const override {
    return !result_ || parent.isValid() ? 0 : static_cast<int>(result_->columns.size());
  }

  QVariant headerData(int section, Qt::Orientation orientation, int role) const override {
    if (result_ && role == Qt::DisplayRole && orientation == Qt::Horizontal) {
      return plain(result_->columns.at(static_cast<std::size_t>(section)));
    }
    return QAbstractTableModel::headerData(section, orientation, role);
  }

  QVariant data(const QModelIndex &index, int role) const override {
    if (!index.isValid() || !result_) return {};
    const auto &value = result_->rows.at(static_cast<std::size_t>(index.row()))
                            .at(static_cast<std::size_t>(index.column()));
    if (role == Qt::DisplayRole) return displayValue(value);
    if (role == typedValueRole) return nativeValue(value);
    if (role == sqlTypeRole) return typeOf(value);
    if (role == Qt::ToolTipRole) return QStringLiteral("%1 · %2").arg(typeOf(value), displayValue(value, 1024));
    if (role == Qt::TextAlignmentRole &&
        (std::holds_alternative<std::int64_t>(value) || std::holds_alternative<double>(value))) {
      return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
    }
    return {};
  }

private:
  const Result *result_ = nullptr;
};

struct QueryWorkspace::Statement {
  QString label;
  QString caseId;
  QString source;
  PackStatus status = PackStatus::error;
  std::optional<std::size_t> rows;
  std::size_t line = 0;
  std::optional<Result> result;
  QString error;
  bool omitted = false;
  bool events = false;
};

struct QueryWorkspace::Request {
  std::uint64_t id = 0;
  std::uint64_t generation = 0;
  QTreeWidgetItem *item = nullptr;
  bool pending = true;
  bool strict = false;
  PackCoverage coverage;
  std::vector<Statement> statements;
};

QueryWorkspace::QueryWorkspace(QWidget *preview, SourceCallback openSource,
                               std::function<void()> reload, QWidget *parent)
    : QWidget(parent), openSource_(std::move(openSource)), reload_(std::move(reload)) {
  setObjectName(QStringLiteral("queryWorkspace"));
  workers_.setMaxThreadCount(3);
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(20, 14, 20, 16);
  layout->setSpacing(11);

  auto *toolbar = new QHBoxLayout;
  auto *open = button(QStringLiteral("Open script"), QStringLiteral("openQueryScript"));
  auto *builder = button(QStringLiteral("Build query"), QStringLiteral("queryBuilder"));
  findEventsButton_ = button(QStringLiteral("Find events"), QStringLiteral("findEvents"));
  findEventsButton_->setToolTip(QStringLiteral("Find lifecycle anchors on an exact indexed file and source line"));
  bindingsButton_ = button(QStringLiteral("Bindings"), QStringLiteral("queryBindings"));
  auto *schema = button(QStringLiteral("Schema"), QStringLiteral("querySchema"));
  auto *help = button(QStringLiteral("Help"), QStringLiteral("queryHelp"));
  generationLabel_ = caption(QStringLiteral("No index"), QStringLiteral("queryMetadata"));
  toolbar->addWidget(open);
  toolbar->addWidget(builder);
  toolbar->addWidget(findEventsButton_);
  toolbar->addWidget(bindingsButton_);
  toolbar->addWidget(schema);
  toolbar->addWidget(help);
  toolbar->addStretch();
  toolbar->addWidget(generationLabel_);
  layout->addLayout(toolbar);

  auto *vertical = new QSplitter(Qt::Vertical);
  vertical->setObjectName(QStringLiteral("queryEditorSplitter"));
  vertical->setChildrenCollapsible(false);
  layout->addWidget(vertical, 1);
  auto *editorPanel = new QWidget;
  auto *editorLayout = new QVBoxLayout(editorPanel);
  editorLayout->setContentsMargins(0, 0, 0, 0);
  editorLayout->setSpacing(7);
  auto *editorHeader = new QHBoxLayout;
  editorHeader->addWidget(caption(QStringLiteral("Query editor")));
  editorHeader->addStretch();
  jobs_ = makeStepper();
  jobs_->setRange(1, static_cast<int>(max_pack_jobs));
  jobs_->setValue(1);
  jobs_->setObjectName(QStringLiteral("queryJobs"));
  jobs_->setAccessibleName(QStringLiteral("Parallel readers"));
  jobs_->setToolTip(QStringLiteral("Run independent statements in a script on separate readers."));
  jobs_->setFixedWidth(54);
  auto *jobsLabel = caption(QStringLiteral("Readers"), QStringLiteral("queryMetadata"));
  jobsLabel->setBuddy(jobs_);
  editorHeader->addWidget(jobsLabel);
  editorHeader->addWidget(jobs_);
  continueOnError_ = new QCheckBox(QStringLiteral("Continue after errors"));
  continueOnError_->setChecked(true);
  continueOnError_->setObjectName(QStringLiteral("queryContinueOnError"));
  editorHeader->addWidget(continueOnError_);
  strict_ = new QCheckBox(QStringLiteral("Strict"));
  strict_->setObjectName(QStringLiteral("queryStrict"));
  strict_->setToolTip(QStringLiteral("Mark requests failed for incomplete indexing or truncated results."));
  editorHeader->addWidget(strict_);
  run_ = button(QStringLiteral("Run query"), QStringLiteral("runQuery"));
  run_->setToolTip(QStringLiteral("Run selection or editor contents (Ctrl+Enter)"));
  editorHeader->addWidget(run_);
  editorLayout->addLayout(editorHeader);
  editor_ = new QPlainTextEdit;
  editor_->setObjectName(QStringLiteral("queryEditor"));
  editor_->setAccessibleName(QStringLiteral("SQL and Sourcequery command editor"));
  editor_->setFont(editorFont());
  editor_->setLineWrapMode(QPlainTextEdit::NoWrap);
  editor_->setPlaceholderText(QStringLiteral("Enter read-only SQL or a Sourcequery command"));
  editor_->setPlainText(QStringLiteral("OVERVIEW;"));
  editor_->setMinimumHeight(84);
  editorLayout->addWidget(editor_);
  vertical->addWidget(editorPanel);

  auto *lower = new QWidget;
  auto *lowerLayout = new QVBoxLayout(lower);
  lowerLayout->setContentsMargins(0, 2, 0, 0);
  lowerLayout->setSpacing(7);
  auto *resultHeader = new QHBoxLayout;
  resultHeader->addWidget(caption(QStringLiteral("Results")));
  resultStatus_ = caption(QStringLiteral("Run a query to see results"), QStringLiteral("queryMetadata"));
  resultStatus_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  resultHeader->addWidget(resultStatus_, 1);
  format_ = new QComboBox;
  format_->addItems({QStringLiteral("Tree"), QStringLiteral("Classic table")});
  format_->setObjectName(QStringLiteral("queryTraceFormat"));
  format_->setAccessibleName(QStringLiteral("Trace results format"));
  format_->setToolTip(QStringLiteral("Trace result display. Other commands always return tables."));
  sourceButton_ = button(QStringLiteral("Open source"), QStringLiteral("queryOpenSource"));
  sourceButton_->setToolTip(QStringLiteral("Open the source location from the current result row"));
  copyStatus_ = button(QStringLiteral("Copy status"), QStringLiteral("copyQueryStatus"));
  copyStatus_->setToolTip(QStringLiteral("Copy CLI-compatible query and coverage records as JSON Lines."));
  resultHeader->addWidget(copyStatus_);
  resultHeader->addWidget(format_);
  resultHeader->addWidget(sourceButton_);
  useStartButton_ = button(QStringLiteral("Use as start"), QStringLiteral("useEventStart"));
  useStartButton_->setToolTip(QStringLiteral("Load the selected event as the lifecycle origin"));
  useDestinationButton_ = button(QStringLiteral("Use as destination"), QStringLiteral("useEventDestination"));
  resultHeader->addWidget(useStartButton_);
  resultHeader->addWidget(useDestinationButton_);
  lowerLayout->addLayout(resultHeader);

  auto *resultSplit = new QSplitter(Qt::Horizontal);
  resultSplit->setObjectName(QStringLiteral("queryResultSplitter"));
  resultSplit->setChildrenCollapsible(false);
  history_ = new QTreeWidget;
  history_->setObjectName(QStringLiteral("queryHistory"));
  history_->setAccessibleName(QStringLiteral("Query requests and statements"));
  history_->setHeaderLabels({QStringLiteral("Request"), QStringLiteral("Status")});
  history_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  history_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  history_->setUniformRowHeights(true);
  history_->setMinimumWidth(200);
  resultSplit->addWidget(history_);

  output_ = new QStackedWidget;
  output_->setMinimumWidth(235);
  notice_ = new QPlainTextEdit;
  notice_->setObjectName(QStringLiteral("queryNotice"));
  notice_->setReadOnly(true);
  notice_->setPlaceholderText(QStringLiteral("Results and query errors appear here."));
  output_->addWidget(notice_);
  table_ = new QTableView;
  table_->setObjectName(QStringLiteral("queryResults"));
  table_->setAccessibleName(QStringLiteral("Typed query results"));
  table_->setFont(editorFont());
  table_->setAlternatingRowColors(true);
  table_->setWordWrap(false);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setShowGrid(false);
  table_->verticalHeader()->setDefaultSectionSize(27);
  table_->verticalHeader()->hide();
  table_->horizontalHeader()->setDefaultSectionSize(132);
  table_->horizontalHeader()->setMinimumSectionSize(60);
  table_->horizontalHeader()->setStretchLastSection(true);
  model_ = new ResultModel(table_);
  table_->setModel(model_);
  output_->addWidget(table_);
  traceTree_ = new QTreeWidget;
  traceTree_->setObjectName(QStringLiteral("queryTree"));
  traceTree_->setAccessibleName(QStringLiteral("Trace tree"));
  traceTree_->setFont(editorFont());
  traceTree_->setUniformRowHeights(true);
  traceTree_->setHeaderLabels({QStringLiteral("Trace hop"), QStringLiteral("Source location")});
  traceTree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  traceTree_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
  traceTree_->setColumnWidth(1, 135);
  output_->addWidget(traceTree_);
  resultSplit->addWidget(output_);
  preview->setMinimumWidth(245);
  resultSplit->addWidget(preview);
  resultSplit->setSizes({205, 550, 295});
  resultSplit->setStretchFactor(1, 1);
  lowerLayout->addWidget(resultSplit, 1);
  vertical->addWidget(lower);
  vertical->setSizes({175, 375});
  vertical->setStretchFactor(0, 1);
  vertical->setStretchFactor(1, 3);

  connect(open, &QPushButton::clicked, this, &QueryWorkspace::openScript);
  connect(bindingsButton_, &QPushButton::clicked, this, &QueryWorkspace::configureBindings);
  connect(schema, &QPushButton::clicked, this, [this] {
    showText(generation_ == 0 ? QStringLiteral("Index schema")
                            : QStringLiteral("Index schema · generation %1").arg(generation_),
             QString::fromStdString(QueryEngine::schema()));
  });
  connect(help, &QPushButton::clicked, this, &QueryWorkspace::showGuide);
  connect(run_, &QPushButton::clicked, this, &QueryWorkspace::runEditor);
  connect(builder, &QPushButton::clicked, this, [this] { buildQuery(); });
  connect(findEventsButton_, &QPushButton::clicked, this, &QueryWorkspace::findEvents);
  connect(useStartButton_, &QPushButton::clicked, this, [this] { useEvent(false); });
  connect(useDestinationButton_, &QPushButton::clicked, this, [this] { useEvent(true); });
  connect(editor_, &QPlainTextEdit::textChanged, this, [this] {
    scriptName_.clear();
    editor_->setToolTip({});
    updateControls();
  });
  connect(jobs_, &QSpinBox::valueChanged, this, [this](int jobs) { continueOnError_->setEnabled(jobs == 1); });
  connect(history_, &QTreeWidget::currentItemChanged, this, &QueryWorkspace::renderRequest);
  connect(format_, &QComboBox::currentIndexChanged, this, [this] { renderRequest(history_->currentItem()); });
  connect(sourceButton_, &QPushButton::clicked, this, [this] { openSelectedLocation(); });
  connect(copyStatus_, &QPushButton::clicked, this, &QueryWorkspace::copyRequestStatus);
  connect(table_, &QAbstractItemView::activated, this, [this] { openSelectedLocation(); });
  connect(traceTree_, &QTreeWidget::currentItemChanged, this, [this] {
    updateControls();
    if (sourceButton_->isEnabled()) openSelectedLocation();
  });
  connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] {
    updateControls();
    if (sourceButton_->isEnabled()) openSelectedLocation();
  });
  table_->setContextMenuPolicy(Qt::ActionsContextMenu);
  auto *openTarget = table_->addAction(QStringLiteral("Open target or origin source"));
  connect(openTarget, &QAction::triggered, this, [this] { openSelectedLocation(true); });
  auto *copy = new QShortcut(QKeySequence::Copy, table_);
  copy->setContext(Qt::WidgetWithChildrenShortcut);
  connect(copy, &QShortcut::activated, this, &QueryWorkspace::copySelectedCells);
  auto *run = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
  run->setContext(Qt::WidgetWithChildrenShortcut);
  connect(run, &QShortcut::activated, this, &QueryWorkspace::runEditor);
  updateControls();
}

QueryWorkspace::~QueryWorkspace() {
  workers_.clear();
  workers_.waitForDone();
}

void QueryWorkspace::setSnapshot(const Workspace &workspace,
                                 std::shared_ptr<const QuerySnapshot> snapshot) {
  generation_ = workspace.generation;
  coverage_ = workspace.coverage;
  indexedPaths_.clear();
  indexedPaths_.reserve(static_cast<qsizetype>(workspace.files.size()));
  for (const auto &file : workspace.files) indexedPaths_.push_back(file.path);
  const auto &coverage = workspace.coverage;
  snapshot_ = std::move(snapshot);
  const auto files = coverage.indexed_files == 1 ? QStringLiteral("1 file")
                       : QStringLiteral("%1 files").arg(coverage.indexed_files);
  generationLabel_->setText(QStringLiteral("Generation %1 · %2").arg(generation_).arg(files));
  const auto partial = coverage.parse_error_files == 1 ? QStringLiteral("1 file with parse errors")
                           : QStringLiteral("%1 files with parse errors").arg(coverage.parse_error_files);
  const auto warnings = coverage.discovery_warnings == 1 ? QStringLiteral("1 discovery warning")
                            : QStringLiteral("%1 discovery warnings").arg(coverage.discovery_warnings);
  generationLabel_->setToolTip(QStringLiteral("%1, %2").arg(partial, warnings));
  if (model_->result()) openSelectedLocation();
  updateControls();
}

void QueryWorkspace::focusEditor() { editor_->setFocus(); }

void QueryWorkspace::openScript() {
  const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Open a query script"), {},
                                                 QStringLiteral("SQL scripts (*.sql);;All files (*)"));
  if (path.isEmpty()) return;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    QMessageBox::warning(this, QStringLiteral("Could not open script"), file.errorString());
    return;
  }
  const auto bytes = file.read(maxScriptBytes + 1);
  if (bytes.size() > maxScriptBytes || file.error() != QFileDevice::NoError || bytes.contains('\0') ||
      !detail::valid_utf8(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())))) {
    QMessageBox::warning(this, QStringLiteral("Could not open script"),
                         QStringLiteral("Use a UTF-8 query file of at most 1 MiB without NUL bytes."));
    return;
  }
  editor_->setPlainText(QString::fromUtf8(bytes));
  scriptName_ = path;
  editor_->setToolTip(path);
  editor_->setFocus();
}

void QueryWorkspace::findEvents() {
  if (!findEventsButton_->isEnabled()) return;
  QDialog picker(this);
  picker.setWindowTitle(QStringLiteral("Find lifecycle events"));
  picker.setMinimumWidth(400);
  auto *form = new QFormLayout(&picker);
  auto *path = new QComboBox;
  path->setObjectName(QStringLiteral("eventFile"));
  path->setEditable(true);
  path->setInsertPolicy(QComboBox::NoInsert);
  path->addItems(indexedPaths_);
  path->completer()->setFilterMode(Qt::MatchContains);
  path->lineEdit()->setPlaceholderText(QStringLiteral("Exact index-relative path"));
  auto *line = makeStepper();
  line->setObjectName(QStringLiteral("eventLine"));
  line->setRange(1, std::numeric_limits<int>::max());
  auto location = Location{lastEventPath_, lastEventLine_, 0};
  if (const auto *result = model_->result(); result && displayedGeneration_ == generation_) {
    const auto selected = selectedLocation(*result, false);
    if (!selected.path.isEmpty()) location = selected;
  }
  if (indexedPaths_.contains(location.path)) path->setCurrentText(location.path);
  line->setValue(std::max(1, location.line));
  form->addRow(QStringLiteral("Indexed file"), path);
  form->addRow(QStringLiteral("Source line"), line);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  auto *submit = buttons->button(QDialogButtonBox::Ok);
  submit->setText(QStringLiteral("Find events"));
  submit->setObjectName(QStringLiteral("runEventPicker"));
  form->addRow(buttons);
  const auto validate = [&] { submit->setEnabled(indexedPaths_.contains(path->currentText())); };
  connect(path, &QComboBox::editTextChanged, &picker, validate);
  connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
  validate();
  if (picker.exec() != QDialog::Accepted || !submit->isEnabled()) return;
  lastEventPath_ = path->currentText();
  lastEventLine_ = line->value();
  launch(QStringLiteral("EVENTS %1 LINE %2;").arg(sqlLiteral(lastEventPath_), QString::number(lastEventLine_)),
         QStringLiteral("Events"), 1);
}

QString QueryWorkspace::currentEventCommand() const {
  if (!displayingEvents_ || displayedGeneration_ != generation_) return {};
  const auto *result = model_->result();
  const auto index = table_->currentIndex();
  if (!result || !index.isValid()) return {};
  const auto row = static_cast<std::size_t>(index.row());
  const auto *value = field(*result, row, {"lifecycle_from"});
  const auto *command = value ? std::get_if<std::string>(value) : nullptr;
  if (!command) return {};
  return QString::fromStdString(*command);
}

void QueryWorkspace::useEvent(bool destination) {
  auto command = currentEventCommand();
  if (!command.startsWith(lifecyclePrefix) || !command.endsWith(u';')) return;
  if (destination) {
    if (generation_ != lifecycleStartGeneration_ || editor_->toPlainText().trimmed() != lifecycleStart_ ||
        lifecycleStart_.isEmpty()) return;
    command = lifecycleStart_.chopped(1) + QStringLiteral(" TO ") + command.mid(lifecyclePrefix.size());
  } else {
    lifecycleStart_ = command;
    lifecycleStartGeneration_ = generation_;
  }
  editor_->setPlainText(command);
  editor_->setFocus();
}

void QueryWorkspace::buildQuery() {
  QDialog dialog(this);
  dialog.setWindowTitle(QStringLiteral("Build a query"));
  auto *form = new QFormLayout(&dialog);
  auto *command = new QComboBox;
  command->setObjectName(QStringLiteral("builderCommand"));
  command->addItems({QStringLiteral("Overview"), QStringLiteral("Definitions"), QStringLiteral("Calls to"),
                     QStringLiteral("Calls from"), QStringLiteral("Locate"), QStringLiteral("Parameter trace"),
                     QStringLiteral("Lifecycle"), QStringLiteral("Offline API reference")});
  form->addRow(QStringLiteral("Command"), command);
  auto *name = new QLineEdit;
  auto *file = new QLineEdit;
  file->setObjectName(QStringLiteral("builderFile"));
  auto *line = makeStepper();
  line->setObjectName(QStringLiteral("builderLine"));
  auto *column = makeStepper();
  column->setObjectName(QStringLiteral("builderColumn"));
  auto *target = new QLineEdit;
  target->setObjectName(QStringLiteral("builderTarget"));
  auto *targetLine = makeStepper();
  targetLine->setObjectName(QStringLiteral("builderTargetLine"));
  auto *targetColumn = makeStepper();
  targetColumn->setObjectName(QStringLiteral("builderTargetColumn"));
  auto *targetSymbol = new QLineEdit;
  auto *depth = makeStepper();
  depth->setObjectName(QStringLiteral("builderDepth"));
  for (auto *coordinate : {line, column, targetLine, targetColumn}) coordinate->setRange(1, 2'000'000'000);
  depth->setRange(1, 64);
  depth->setValue(3);
  file->setPlaceholderText(QStringLiteral("Path relative to the index root"));
  form->addRow(QStringLiteral("Name or symbol"), name);
  form->addRow(QStringLiteral("File"), file);
  form->addRow(QStringLiteral("Line"), line);
  form->addRow(QStringLiteral("Byte column"), column);
  form->addRow(QStringLiteral("Destination file (optional)"), target);
  form->addRow(QStringLiteral("Destination line"), targetLine);
  form->addRow(QStringLiteral("Destination byte column"), targetColumn);
  form->addRow(QStringLiteral("Destination symbol (optional)"), targetSymbol);
  form->addRow(QStringLiteral("Depth"), depth);
  auto *actions = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  actions->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Load in editor"));
  form->addRow(actions);
  connect(actions, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  const auto fields = [=, &dialog](int index) {
    form->setRowVisible(name, index != 0 && index != 4);
    form->setRowVisible(file, index != 0 && index != 7);
    form->setRowVisible(line, index == 4 || index == 6);
    form->setRowVisible(column, index == 6);
    form->setRowVisible(target, index == 6);
    form->setRowVisible(targetLine, index == 6);
    form->setRowVisible(targetColumn, index == 6);
    form->setRowVisible(targetSymbol, index == 6);
    form->setRowVisible(depth, index == 5 || index == 6);
    depth->setMaximum(index == 5 ? 16 : 64);
    dialog.adjustSize();
  };
  connect(command, &QComboBox::currentIndexChanged, &dialog, fields);
  fields(0);
  if (dialog.exec() != QDialog::Accepted) return;

  const int index = command->currentIndex();
  const auto fromFile = sqlLiteral(file->text());
  const auto symbol = name->text().isEmpty() ? QString{} : QStringLiteral(" SYMBOL %1").arg(sqlLiteral(name->text()));
  QString statement;
  const QStringList prefixes{QStringLiteral("OVERVIEW"), QStringLiteral("DEFINITIONS"),
                              QStringLiteral("CALLS TO"), QStringLiteral("CALLS FROM")};
  if (index == 0) statement = prefixes.front();
  if (index >= 1 && index <= 3) {
    statement = QStringLiteral("%1 %2").arg(prefixes.at(index), sqlLiteral(name->text()));
    if (!file->text().isEmpty()) statement += QStringLiteral(" FILE %1").arg(fromFile);
  }
  if (index == 4) statement = QStringLiteral("LOCATE %1 LINE %2").arg(fromFile, QString::number(line->value()));
  if (index == 5) {
    statement = QStringLiteral("TRACE PARAMETER %1").arg(sqlLiteral(name->text()));
    if (!file->text().isEmpty()) statement += QStringLiteral(" FILE %1").arg(fromFile);
    statement += QStringLiteral(" DEPTH %1").arg(depth->value());
  }
  if (index == 6) {
    statement = QStringLiteral("LIFECYCLE FROM %1 LINE %2 COLUMN %3%4")
                    .arg(fromFile, QString::number(line->value()), QString::number(column->value()), symbol);
    if (!target->text().isEmpty()) {
      statement += QStringLiteral(" TO %1 LINE %2 COLUMN %3")
                       .arg(sqlLiteral(target->text()), QString::number(targetLine->value()),
                            QString::number(targetColumn->value()));
      if (!targetSymbol->text().isEmpty()) {
        statement += QStringLiteral(" SYMBOL %1").arg(sqlLiteral(targetSymbol->text()));
      }
    }
    statement += QStringLiteral(" DEPTH %1").arg(depth->value());
  }
  if (index == 7) statement = QStringLiteral("DANGEROUS %1").arg(sqlLiteral(name->text()));
  scriptName_.clear();
  editor_->setToolTip({});
  editor_->setPlainText(statement + u';');
  editor_->setFocus();
}

void QueryWorkspace::configureBindings() {
  QDialog dialog(this);
  dialog.setWindowTitle(QStringLiteral("Query bindings"));
  dialog.resize(540, 370);
  auto *layout = new QVBoxLayout(&dialog);
  auto *list = new QTreeWidget;
  list->setObjectName(QStringLiteral("bindingList"));
  list->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Type"), QStringLiteral("Value")});
  list->header()->setStretchLastSection(true);
  list->setRootIsDecorated(false);
  auto draft = bindings_;
  const auto refresh = [&] {
    list->clear();
    for (const auto &[name, value] : draft) {
      new QTreeWidgetItem(list, {QString::fromStdString(name), typeOf(value), displayValue(value)});
    }
  };
  refresh();
  layout->addWidget(list, 1);
  auto *form = new QFormLayout;
  auto *name = new QLineEdit;
  name->setObjectName(QStringLiteral("bindingName"));
  name->setPlaceholderText(QStringLiteral("name"));
  auto *type = new QComboBox;
  type->setObjectName(QStringLiteral("bindingType"));
  type->addItems({QStringLiteral("TEXT"), QStringLiteral("INTEGER"), QStringLiteral("REAL"), QStringLiteral("NULL")});
  auto *value = new QPlainTextEdit;
  value->setObjectName(QStringLiteral("bindingValue"));
  value->setMaximumHeight(82);
  form->addRow(QStringLiteral("Binding name"), name);
  form->addRow(QStringLiteral("Value type"), type);
  form->addRow(QStringLiteral("Value"), value);
  layout->addLayout(form);
  auto *row = new QHBoxLayout;
  auto *set = button(QStringLiteral("Set binding"), QStringLiteral("setBinding"));
  auto *remove = button(QStringLiteral("Unset"), QStringLiteral("unsetBinding"));
  row->addWidget(set);
  row->addWidget(remove);
  row->addStretch();
  auto *actions = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel);
  row->addWidget(actions);
  layout->addLayout(row);
  connect(type, &QComboBox::currentTextChanged, &dialog, [=](const QString &selected) {
    value->setEnabled(selected != QStringLiteral("NULL"));
  });
  connect(list, &QTreeWidget::itemClicked, &dialog, [&](QTreeWidgetItem *item) {
    name->setText(item->text(0));
    type->setCurrentText(item->text(1));
    value->setPlainText(nativeValue(draft.at(item->text(0).toStdString())).toString());
  });
  connect(set, &QPushButton::clicked, &dialog, [&] {
    static const QRegularExpression validName(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    const auto key = name->text().trimmed();
    if (!validName.match(key).hasMatch()) {
      QMessageBox::warning(&dialog, QStringLiteral("Invalid binding name"),
                           QStringLiteral("Use ASCII letters, digits and underscores, beginning with a letter or underscore."));
      return;
    }
    bool ok = true;
    Value parsed;
    if (type->currentIndex() == 0) parsed = value->toPlainText().toStdString();
    if (type->currentIndex() == 1) parsed = std::int64_t(value->toPlainText().toLongLong(&ok));
    if (type->currentIndex() == 2) {
      const double real = value->toPlainText().toDouble(&ok);
      ok = ok && std::isfinite(real);
      parsed = real;
    }
    if (!ok) {
      QMessageBox::warning(&dialog, QStringLiteral("Invalid binding value"),
                           QStringLiteral("Enter a number of the selected type."));
      return;
    }
    draft[key.toStdString()] = std::move(parsed);
    refresh();
  });
  connect(remove, &QPushButton::clicked, &dialog, [&] {
    draft.erase(name->text().trimmed().toStdString());
    refresh();
  });
  connect(actions->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dialog, &QDialog::accept);
  connect(actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  if (dialog.exec() == QDialog::Accepted) {
    bindings_ = std::move(draft);
    bindingsButton_->setText(bindings_.empty() ? QStringLiteral("Bindings")
                                              : QStringLiteral("Bindings (%1)").arg(bindings_.size()));
  }
}

void QueryWorkspace::showText(const QString &title, const QString &text) {
  QDialog dialog(this);
  dialog.setWindowTitle(title);
  dialog.resize(730, 540);
  auto *layout = new QVBoxLayout(&dialog);
  auto *body = new QPlainTextEdit(text);
  body->setFont(editorFont());
  body->setReadOnly(true);
  layout->addWidget(body);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
  connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);
  dialog.exec();
}

void QueryWorkspace::showGuide() {
  char versionOption[] = "--version";
  char helpOption[] = "--help";
  auto text = usage(versionOption).trimmed() + QStringLiteral(" · index generation %1\n\n").arg(generation_);
  text += QStringLiteral(
      "Ctrl+Enter executes the selection, or every statement in the editor.\n"
      "Open script loads a UTF-8 SQL or command file. Separate statements with semicolons.\n"
      "Each request keeps the bindings and index generation it started with.\n"
      "Parallel readers continue after individual statement errors. For stop-on-error, use one reader.\n"
      "Strict mode fails a request on incomplete indexing or truncated results. Copy status exports JSON Lines.\n"
      "Select a result row to open its indexed location. For TRACE, choose Tree or Classic table.\n\n"
      "SELECT …;  WITH … SELECT …;  OVERVIEW;\n"
      "DEFINITIONS 'greet' FILE 'compose.js';\n"
      "CALLS TO 'frame';  CALLS FROM 'greet';\n"
      "LOCATE 'compose.js' LINE 5;\n"
      "EVENTS 'badges.js' LINE 2;  Find the indexed event coordinates on an exact source line.\n"
      "  Find events opens a picker. Select a usable row and load it as a lifecycle start or destination.\n"
      "TRACE PARAMETER :name IN 'greet' FILE 'compose.js' DEPTH 2;\n"
      "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 TO 'board.js' LINE 1 COLUMN 22;\n"
      "  Optionally add TO 'path' LINE n COLUMN n [SYMBOL 'name'] before DEPTH.\n"
      "DANGEROUS 'strcpy';  Exact offline migration reference for one known API.\n\n"
      "Reload (Ctrl+R) rebuilds the index and keeps bindings.\n"
      "Bindings sets, lists, replaces or unsets named values. Schema shows the index definition.\n"
      "Closing discards queued requests and waits for active requests on their retained generation.\n\n");
  text += usage(helpOption);
  showText(QStringLiteral("Sourcequery commands and version"), text);
}

void QueryWorkspace::updateControls() {
  run_->setEnabled(running_ < maxRequests && !editor_->toPlainText().trimmed().isEmpty());
  const auto *item = history_->currentItem();
  copyStatus_->setEnabled(item && (item->parent() || item->childCount() > 0));
  findEventsButton_->setEnabled(snapshot_ && !indexedPaths_.empty() && running_ < maxRequests);
  useStartButton_->setVisible(displayingEvents_);
  useDestinationButton_->setVisible(displayingEvents_);
  format_->setVisible(!displayingEvents_);
  const bool available = !currentEventCommand().isEmpty();
  const bool editableStart = generation_ == lifecycleStartGeneration_ && !lifecycleStart_.isEmpty() &&
                             editor_->toPlainText().trimmed() == lifecycleStart_;
  useStartButton_->setEnabled(available);
  useStartButton_->setToolTip(available ? QStringLiteral("Load the selected event as the lifecycle origin")
      : (displayedGeneration_ != generation_ ? QStringLiteral("Find this event again on the current index")
          : QStringLiteral("Choose an event with an available lifecycle selector")));
  useDestinationButton_->setEnabled(available && editableStart);
  useDestinationButton_->setToolTip(editableStart ? QStringLiteral("Add the selected event to the lifecycle draft")
      : QStringLiteral("Set an event as the start before choosing a destination"));
  const auto *result = model_->result();
  sourceButton_->setEnabled(result && !selectedLocation(*result, false).path.isEmpty());
}

void QueryWorkspace::runEditor() {
  if (!run_->isEnabled()) return;
  auto script = editor_->textCursor().selectedText();
  const bool selection = editor_->textCursor().hasSelection();
  if (selection) script.replace(QChar::ParagraphSeparator, u'\n');
  else script = editor_->toPlainText();
  const auto command = script.trimmed();
  if (command == QStringLiteral(".reload")) {
    reload_();
    return;
  }
  if (command == QStringLiteral(".schema")) {
    showText(QStringLiteral("Index schema"), QString::fromStdString(QueryEngine::schema()));
    return;
  }
  if (command == QStringLiteral(".help")) {
    showGuide();
    return;
  }
  if (command == QStringLiteral(".params")) {
    configureBindings();
    return;
  }
  if (command == QStringLiteral(".format tree") || command == QStringLiteral(".format classic")) {
    format_->setCurrentIndex(command.endsWith(QStringLiteral("tree")) ? 0 : 1);
    return;
  }
  if (command == QStringLiteral(".quit")) {
    window()->close();
    return;
  }
  QString source = scriptName_.isEmpty() ? QStringLiteral("Editor") : scriptName_;
  if (selection && !scriptName_.isEmpty()) {
    const auto firstLine = editor_->document()->findBlock(editor_->textCursor().selectionStart()).blockNumber();
    script.prepend(QString(firstLine, u'\n'));
  } else if (selection) {
    source = QStringLiteral("Editor selection");
  }
  launch(script, source, jobs_->value());
}

void QueryWorkspace::launch(QString script, QString title, int jobs) {
  if (requests_.size() >= maxHistory) {
    const auto oldest = std::find_if(requests_.begin(), requests_.end(),
                                     [](const auto &request) { return !request->pending; });
    if (oldest != requests_.end()) {
      const QSignalBlocker blocker(history_);
      model_->show(nullptr);
      delete (*oldest)->item;
      requests_.erase(oldest);
    }
  }
  const auto id = nextId_++;
  auto request = std::make_unique<Request>();
  request->id = id;
  request->generation = generation_;
  request->coverage = coverage_;
  request->strict = strict_->isChecked();
  const auto label = title == QStringLiteral("Editor") ? script.trimmed().section(u'\n', 0, 0).left(38)
                                                     : QFileInfo(title).fileName();
  request->item = new QTreeWidgetItem({QStringLiteral("#%1 · %2").arg(id).arg(label),
                                       QStringLiteral("Queued")});
  request->item->setData(0, requestIdRole, QVariant::fromValue<qulonglong>(id));
  request->item->setData(0, statementIndexRole, -1);
  history_->insertTopLevelItem(0, request->item);
  history_->setCurrentItem(request->item);
  requests_.push_back(std::move(request));
  ++running_;
  renderRequest(history_->currentItem());
  const auto queued = Clock::now();
  const auto snapshot = snapshot_;
  const auto bindings = bindings_;
  const bool keepGoing = jobs > 1 || continueOnError_->isChecked();
  workers_.start([this, id, script = std::move(script), title = std::move(title), jobs, keepGoing,
                  snapshot, bindings, queued] {
    const auto started = Clock::now();
    QMetaObject::invokeMethod(this, [this, id] {
      const auto found = std::find_if(requests_.begin(), requests_.end(),
                                       [id](const auto &request) { return request->id == id; });
      if (found != requests_.end()) (*found)->item->setText(1, QStringLiteral("Running"));
    }, Qt::QueuedConnection);
    std::vector<Statement> statements;
    try {
      const auto queries = parse_query_pack(script.toStdString(), title.toStdString());
      if (queries.empty()) throw QueryError("Enter at least one statement.");
      // Validate all identifiers before serial fail-fast or offline execution can return early.
      std::set<std::string> identifiers;
      for (std::size_t index = 0; index < queries.size(); ++index) {
        const auto queryId = pack_query_id(queries[index], index);
        if (!identifiers.insert(queryId).second) throw QueryError("duplicate query ID: " + queryId);
      }
      std::size_t retainedBytes = 0;
      const PackReceiver receive = [&](std::size_t index, const PackQuery &query, PackOutcome outcome) {
        Statement statement;
        statement.label = plain(query.sql, 65);
        static const QRegularExpression events(QStringLiteral("^EVENTS\\b"),
                                               QRegularExpression::CaseInsensitiveOption);
        statement.events = events.match(QString::fromStdString(query.sql).trimmed()).hasMatch();
        statement.caseId = QString::fromStdString(pack_query_id(query, index));
        statement.source = QString::fromStdString(query.source);
        statement.line = query.line;
        statement.status = pack_status(outcome);
        if (auto *result = std::get_if<Result>(&outcome)) {
          statement.rows = result->rows.size();
          std::size_t bytes = result->rows.size() * sizeof(std::vector<Value>);
          for (const auto &row : result->rows) {
            bytes += row.size() * sizeof(Value);
            for (const auto &cell : row) {
              if (const auto *text = std::get_if<std::string>(&cell)) bytes += text->size();
              if (const auto *blob = std::get_if<Blob>(&cell)) bytes += blob->size();
            }
          }
          if (bytes <= maxRetainedResultBytes - retainedBytes) {
            retainedBytes += bytes;
            statement.result = std::move(*result);
          } else {
            statement.omitted = true;
            statement.error = QStringLiteral("Query returned %1 rows. Run this statement by itself to display them.")
                                  .arg(result->rows.size());
          }
        } else {
          statement.error = QString::fromStdString(std::get<std::string>(outcome));
        }
        statements.push_back(std::move(statement));
      };
      if (snapshot) {
        auto reader = snapshot->reader();
        if (keepGoing) {
          run_query_pack(*reader, bindings, queries, static_cast<std::size_t>(jobs), receive);
        } else {
          for (std::size_t index = 0; index < queries.size(); ++index) {
            run_query_pack(*reader, bindings, {queries[index]}, 1,
                [&](std::size_t, const PackQuery &query, PackOutcome outcome) {
                  receive(index, query, std::move(outcome));
                });
            if (!statements.back().result && !statements.back().omitted) break;
          }
        }
      } else {
        for (std::size_t index = 0; index < queries.size(); ++index) {
          const auto &query = queries[index];
          try {
            auto result = QueryEngine::reference(query.sql, bindings);
            if (!result) throw QueryError("Open a folder before running an index query.");
            receive(index, query, std::move(*result));
          } catch (const std::exception &error) {
            receive(index, query, std::string(error.what()));
            if (!keepGoing) break;
          }
        }
      }
    } catch (const std::exception &error) {
      Statement failure;
      failure.label = QStringLiteral("Request error");
      failure.error = QString::fromUtf8(error.what());
      statements.push_back(std::move(failure));
    }
    const auto queueMs = std::chrono::duration<double, std::milli>(started - queued).count();
    const auto runMs = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
    QMetaObject::invokeMethod(this, [this, id, statements = std::move(statements), queueMs, runMs]() mutable {
      finish(id, std::move(statements), queueMs, runMs);
    }, Qt::QueuedConnection);
  });
}

void QueryWorkspace::finish(std::uint64_t id, std::vector<Statement> statements, double queueMs, double runMs) {
  --running_;
  const auto found = std::find_if(requests_.begin(), requests_.end(),
                                  [id](const auto &request) { return request->id == id; });
  if (found == requests_.end()) return;
  auto &request = **found;
  request.pending = false;
  request.statements = std::move(statements);
  int errors = 0;
  bool truncated = false;
  for (std::size_t index = 0; index < request.statements.size(); ++index) {
    const auto &statement = request.statements[index];
    if (statement.status == PackStatus::error) ++errors;
    truncated |= statement.status == PackStatus::truncated;
    auto *item = new QTreeWidgetItem(request.item,
        {statement.caseId.startsWith(QStringLiteral("query-")) ? statement.label :
             (statement.caseId.isEmpty() ? statement.label : statement.caseId),
         QString::fromLatin1(pack_status_name(statement.status))});
    item->setData(0, requestIdRole, QVariant::fromValue<qulonglong>(id));
    item->setData(0, statementIndexRole, static_cast<int>(index));
    item->setToolTip(0, statement.status == PackStatus::error ? plain(statement.error.toStdString(), 512)
        : QStringLiteral("%1\n%2:%3").arg(statement.label, statement.source, QString::number(statement.line)));
  }
  const bool strictFailure = request.strict && (truncated || !pack_coverage_complete(request.coverage));
  auto status = QStringLiteral("Done");
  if (errors == 1) status = QStringLiteral("1 error");
  if (errors > 1) status = QStringLiteral("%1 errors").arg(errors);
  request.item->setText(1, strictFailure ? QStringLiteral("Strict failed") : status);
  request.item->setToolTip(0, QStringLiteral("Request %1 · generation %2\nQueued %3 · ran %4")
                                    .arg(id).arg(request.generation).arg(formatDuration(queueMs), formatDuration(runMs)));
  request.item->setExpanded(true);
  if (history_->currentItem() == request.item && request.item->childCount() > 0) {
    history_->setCurrentItem(request.item->child(0));
  }
  updateControls();
}

void QueryWorkspace::renderRequest(QTreeWidgetItem *item) {
  displayingEvents_ = false;
  model_->show(nullptr);
  openSource_({}, generation_);
  output_->setCurrentWidget(notice_);
  format_->setEnabled(false);
  if (!item) {
    notice_->clear();
    resultStatus_->setText(QStringLiteral("Run a query to see results"));
    updateControls();
    return;
  }
  const auto id = item->data(0, requestIdRole).toULongLong();
  const auto found = std::find_if(requests_.begin(), requests_.end(),
                                  [id](const auto &request) { return request->id == id; });
  if (found == requests_.end()) return;
  const auto &request = **found;
  displayedGeneration_ = request.generation;
  const auto meta = QStringLiteral("#%1 · generation %2").arg(id).arg(request.generation);
  const auto index = item->data(0, statementIndexRole).toInt();
  if (index < 0) {
    resultStatus_->setText(meta);
    notice_->setPlainText(request.pending ? QStringLiteral("Queued or running on this generation.")
                                          : QStringLiteral("Select a statement to inspect its result."));
    updateControls();
    return;
  }
  const auto &statement = request.statements.at(static_cast<std::size_t>(index));
  if (!statement.result) {
    resultStatus_->setText(meta + (statement.omitted ? QStringLiteral(" · Rows omitted") : QStringLiteral(" · Error")));
    notice_->setPlainText(plain(statement.error.toStdString(), 4096));
    updateControls();
    return;
  }
  const auto &result = *statement.result;
  displayingEvents_ = statement.events;
  const auto rendering = Clock::now();
  const auto rows = displayingEvents_ ? (result.rows.size() == 1 ? QStringLiteral("1 event")
                       : QStringLiteral("%1 events").arg(result.rows.size()))
      : (result.rows.size() == 1 ? QStringLiteral("1 row") : QStringLiteral("%1 rows").arg(result.rows.size()));
  auto status = QStringLiteral("%1 · %2 · %3").arg(meta, statement.caseId, rows);
  if (request.generation > 0 && !pack_coverage_complete(request.coverage)) {
    status += request.coverage.indexed_files == 0 ? QStringLiteral(" · Empty index") : QStringLiteral(" · Partial index");
  }
  if (result.truncated) status += QStringLiteral(" · Truncated");
  if (result.trace_limited) status += QStringLiteral(" · Trace limit");
  resultStatus_->setText(status);
  format_->setEnabled(result.trace);
  model_->show(&result);
  if (result.trace && format_->currentIndex() == 0) {
    output_->setCurrentWidget(traceTree_);
    populateTrace(result);
  } else {
    output_->setCurrentWidget(table_);
    const auto font = table_->fontMetrics();
    auto *header = table_->horizontalHeader();
    // Put the event identity and UTF-8 byte column first, while retaining the native model order.
    const std::vector<int> eventOrder{5, 4, 2, 7, 0, 1, 3, 6, 8};
    const bool reorder = displayingEvents_ && model_->columnCount() == static_cast<int>(eventOrder.size());
    for (int visual = 0; visual < model_->columnCount(); ++visual) {
      const int logical = reorder ? eventOrder.at(static_cast<std::size_t>(visual)) : visual;
      if (header->visualIndex(logical) != visual) header->moveSection(header->visualIndex(logical), visual);
    }
    for (int column = 0; column < model_->columnCount(); ++column) {
      const auto name = model_->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
      const auto width = font.horizontalAdvance(name) + 24;
      if (name == QStringLiteral("path") || name.endsWith(QStringLiteral("_path"))) {
        table_->setColumnWidth(column, std::max(width, 148));
      } else if (displayingEvents_ && (name == QStringLiteral("symbol") || name == QStringLiteral("kind"))) {
        table_->setColumnWidth(column, std::max(width, 89));
      } else if (name.contains(QStringLiteral("line")) || name.contains(QStringLiteral("column"))) {
        table_->setColumnWidth(column, std::max(width, 60));
      } else {
        table_->setColumnWidth(column, std::max(width, 118));
      }
    }
    if (!result.rows.empty() && !result.columns.empty()) table_->setCurrentIndex(model_->index(0, 0));
  }
  const auto renderMs = std::chrono::duration<double, std::milli>(Clock::now() - rendering).count();
  resultStatus_->setToolTip(status + QStringLiteral("\n") + request.item->toolTip(0) +
                            QStringLiteral(" · rendered %1").arg(formatDuration(renderMs)));
  updateControls();
}

void QueryWorkspace::populateTrace(const Result &result) {
  traceTree_->clear();
  std::map<std::pair<std::int64_t, std::string>, QTreeWidgetItem *> items;
  const auto locationText = [](const Location &location) {
    auto text = location.path;
    if (location.line > 0) text += QStringLiteral(":%1").arg(location.line);
    if (location.column > 0) text += QStringLiteral(":%1").arg(location.column);
    return text;
  };
  for (std::size_t row = 0; row < result.rows.size(); ++row) {
    const auto &trace = result.trace_rows.at(row);
    const auto text = [&](std::initializer_list<std::string_view> names) {
      const auto *value = field(result, row, names);
      return value ? displayValue(*value) : QString{};
    };
    auto origin = sourceLocation(result, row, false);
    if (result.cross_trace) origin.path = text({"origin_path"});
    origin.line = static_cast<int>(trace.origin_line);
    origin.column = static_cast<int>(trace.origin_column);
    const auto id = trace.origin_id > 0 ? trace.origin_id : -static_cast<std::int64_t>(row + 1);
    auto &root = items[{id, {}}];
    if (!root) {
      root = new QTreeWidgetItem(traceTree_, {QStringLiteral("%1(%2)")
          .arg(text({"origin_function", "function_name"}), text({"origin_parameter", "parameter"})),
          locationText(origin)});
      root->setData(0, traceRowRole, static_cast<int>(row));
      root->setData(0, traceOriginRole, true);
    }
    const auto path = trace.argument_path.empty() ? std::string("-") + std::to_string(row) : trace.argument_path;
    auto *parent = root;
    std::size_t offset = 0;
    for (std::size_t slash = path.find('/'); slash != std::string::npos; slash = path.find('/', offset)) {
      auto &branch = items[{id, path.substr(0, slash)}];
      if (!branch) branch = new QTreeWidgetItem(parent, {QStringLiteral("Earlier hop omitted")});
      parent = branch;
      offset = slash + 1;
    }
    auto &node = items[{id, path}];
    if (!node) node = new QTreeWidgetItem(parent);
    const auto target = text({"target_function"});
    const auto label = target.isEmpty() ? text({"callee"})
                                        : QStringLiteral("%1(%2)").arg(target, text({"target_parameter"}));
    const auto status = text({"status"});
    auto line = QStringLiteral("%1 ← %2").arg(label, text({"argument"}));
    if (!status.isEmpty()) line += QStringLiteral(" [%1]").arg(status);
    node->setText(0, line);
    node->setText(1, locationText(sourceLocation(result, row, false)));
    node->setData(0, traceRowRole, static_cast<int>(row));
    node->setToolTip(0, QStringLiteral("%1\nVia %2\n%3").arg(line, text({"via"}), text({"breadcrumbs"})));
  }
  if (traceTree_->topLevelItemCount() == 0) {
    new QTreeWidgetItem(traceTree_, {QStringLiteral("No matching hops")});
  }
  traceTree_->expandToDepth(result.rows.size() < 300 ? 16 : 2);
  traceTree_->setCurrentItem(traceTree_->topLevelItem(0));
}

Location QueryWorkspace::selectedLocation(const Result &result, bool target) const {
  if (output_->currentWidget() == table_ && table_->currentIndex().isValid()) {
    return sourceLocation(result, static_cast<std::size_t>(table_->currentIndex().row()), target);
  }
  const auto *item = traceTree_->currentItem();
  if (output_->currentWidget() != traceTree_ || !item || !item->data(0, traceRowRole).isValid()) return {};
  const auto row = static_cast<std::size_t>(item->data(0, traceRowRole).toInt());
  if (!item->data(0, traceOriginRole).toBool()) return sourceLocation(result, row, target);
  const auto &trace = result.trace_rows.at(row);
  auto location = sourceLocation(result, row, false);
  if (const auto *origin = field(result, row, {"origin_path"})) location.path = displayValue(*origin);
  location.line = static_cast<int>(trace.origin_line);
  location.column = static_cast<int>(trace.origin_column);
  return location;
}

void QueryWorkspace::openSelectedLocation(bool target) {
  const auto *result = model_->result();
  if (result) openSource_(selectedLocation(*result, target), displayedGeneration_);
}

void QueryWorkspace::copyRequestStatus() {
  const auto *item = history_->currentItem();
  if (!item) return;
  const auto id = item->data(0, requestIdRole).toULongLong();
  const auto found = std::find_if(requests_.begin(), requests_.end(),
                                  [id](const auto &request) { return request->id == id; });
  if (found == requests_.end() || (*found)->pending) return;
  const auto &request = **found;
  const auto &coverage = request.coverage;
  const auto jsonLine = [](const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n'; };
  const auto key = [](const char *name) { return QString::fromLatin1(name); };
  auto output = jsonLine({{key("type"), QStringLiteral("coverage")},
                          {key("indexed_files"), static_cast<qint64>(coverage.indexed_files)},
                          {key("parse_error_files"), static_cast<qint64>(coverage.parse_error_files)},
                          {key("discovery_warnings"), static_cast<qint64>(coverage.discovery_warnings)},
                          {key("complete"), pack_coverage_complete(coverage)}});
  for (std::size_t index = 0; index < request.statements.size(); ++index) {
    const auto &statement = request.statements[index];
    if (statement.caseId.isEmpty()) continue;
    QJsonObject record{{key("type"), QStringLiteral("query")},
                       {key("id"), statement.caseId},
                       {key("index"), static_cast<qint64>(index + 1)},
                       {key("status"), QString::fromLatin1(pack_status_name(statement.status))},
                       {key("source"), statement.source.isEmpty() ? QJsonValue() : QJsonValue(statement.source)},
                       {key("line"), statement.source.isEmpty() ? QJsonValue() : QJsonValue(static_cast<qint64>(statement.line))},
                       {key("rows"), statement.rows ? QJsonValue(static_cast<qint64>(*statement.rows)) : QJsonValue()}};
    if (statement.status == PackStatus::error) record.insert(key("error"), statement.error);
    output += jsonLine(record);
  }
  QApplication::clipboard()->setText(QString::fromUtf8(output));
}

void QueryWorkspace::copySelectedCells() {
  auto cells = table_->selectionModel()->selectedIndexes();
  if (cells.empty()) return;
  std::sort(cells.begin(), cells.end());
  QString output;
  int row = cells.front().row();
  for (const auto &cell : cells) {
    if (!output.isEmpty()) output += cell.row() == row ? u'\t' : u'\n';
    output += cell.data(Qt::DisplayRole).toString();
    row = cell.row();
  }
  QApplication::clipboard()->setText(output);
}

} // namespace sq::gui
