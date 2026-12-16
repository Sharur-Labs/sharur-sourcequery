#include "experiments.hpp"

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>

namespace sq::gui {
namespace {

constexpr qsizetype maxSqlBytes = 64 * 1024;
constexpr qsizetype maxOutputBytes = 128 * 1024;

enum class Tool { siblings, shapes, retarget, routes, explain, anchor, companions, coverage };
enum class Stop { none, cancelled, outputLimit };

struct Experiment {
  Tool tool;
  const char *name;
  const char *program;
  const char *sql;
  const char *help;
  const char *demoRoot;
};

constexpr std::array catalog{
    Experiment{Tool::siblings, "Structural siblings (#17)", "build/sourcequery",
               "experiments/siblings/siblings.sql",
               "Compare a function’s parameter count and ordered call arities across languages.",
               "experiments/siblings/fixture"},
    Experiment{Tool::shapes, "Observed call shapes (#18)", "build/sourcequery",
               "experiments/call-shapes/report.sql",
               "Group the indexed argument forms seen at calls to a definition.",
               "experiments/call-shapes/fixture"},
    Experiment{Tool::retarget, "Changed call targets (#19)", "build/retarget", "",
               "Compare the targets of unchanged JavaScript calls across two source snapshots.",
               ""},
    Experiment{Tool::routes, "Modeled call routes (#21)", "build/sourcequery-routes", "",
               "Compare modeled paths between two definitions with and without a waypoint.",
               "experiments/routes/fixture"},
    Experiment{Tool::explain, "Explain a call (#22)", "build/experiments/explain-call", "",
               "Inspect the resolver evidence for a JavaScript call at an exact source location.",
               "experiments/explain-call/fixtures"},
    Experiment{Tool::anchor, "Callers of a definition (#23)", "build/anchor", "",
               "List outgoing calls and resolved incoming callers for an exact definition.",
               "experiments/anchor/fixture"},
    Experiment{Tool::companions, "Change companions (#24)", "build/companions", "",
               "Compare recent co-edits in a local Git range with modeled direct calls.", ""},
    Experiment{Tool::coverage, "Exact call coverage (#25)", "build/coverage", "",
               "List exact written call matches and inspect paging and indexing diagnostics.",
               "experiments/anchor/fixture"},
};

QString canonicalDirectory(const QString &value) {
  if (value.isEmpty() || value.contains(QChar::Null)) {
    return {};
  }
  const QFileInfo info(value);
  return info.isDir() ? QDir::fromNativeSeparators(info.canonicalFilePath()) : QString{};
}

bool containsPath(const QString &root, const QString &path) {
#ifdef Q_OS_WIN
  constexpr auto sensitivity = Qt::CaseInsensitive;
#else
  constexpr auto sensitivity = Qt::CaseSensitive;
#endif
  return root.compare(path, sensitivity) == 0 ||
         path.startsWith(root.endsWith(u'/') ? root : root + u'/', sensitivity);
}

bool withinAny(const QStringList &roots, const QString &path) {
  return std::any_of(roots.begin(), roots.end(),
                     [&](const QString &root) { return containsPath(root, path); });
}

QString installedFile(const QString &root, const char *relative) {
  const auto path = QDir(root).filePath(QString::fromLatin1(relative));
  const QFileInfo info(path);
  return info.isFile() && info.canonicalFilePath() == path ? path : QString{};
}

bool nativeProgram(const QString &path) {
  if (path.isEmpty() || !QFileInfo(path).isExecutable()) {
    return false;
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  const auto magic = file.read(4);
#ifdef Q_OS_WIN
  return magic.startsWith("MZ");
#elif defined(Q_OS_MACOS)
  return magic == QByteArray::fromHex("feedface") || magic == QByteArray::fromHex("cefaedfe") ||
         magic == QByteArray::fromHex("feedfacf") || magic == QByteArray::fromHex("cffaedfe") ||
         magic == QByteArray::fromHex("cafebabe") || magic == QByteArray::fromHex("cafebabf");
#else
  return magic == QByteArrayLiteral("\x7f"
                                    "ELF");
#endif
}

QString textBinding(const QString &name, const QString &value) {
  const auto json = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
  return name + u'=' + QString::fromUtf8(json.mid(1, json.size() - 2));
}

bool relativeSourcePath(const QString &path) {
  return !path.isEmpty() && !path.contains(QChar::Null) && !QDir::isAbsolutePath(path) &&
         QDir::fromNativeSeparators(path) == path && path != QStringLiteral(".") &&
         !path.split(u'/').contains(QStringLiteral("..")) && QDir::cleanPath(path) == path;
}

QProcessEnvironment environmentFor(const QStringList &roots, bool history, QString &error) {
  auto environment = QProcessEnvironment::systemEnvironment();
  const auto suppliedPath = environment.value(QStringLiteral("PATH"));
  for (const auto &key : environment.keys()) {
    if (key.startsWith(QStringLiteral("GIT_")) || key.startsWith(QStringLiteral("LD_")) ||
        key.startsWith(QStringLiteral("DYLD_"))) {
      environment.remove(key);
    }
  }
  environment.remove(QStringLiteral("PATH"));
  if (!history) {
    return environment;
  }

  // The history companion uses execvp("git"). Give it a single verified
  // directory outside all analyzed roots, never the current directory.
  for (const auto &item : suppliedPath.split(QDir::listSeparator(), Qt::SkipEmptyParts)) {
    if (!QDir::isAbsolutePath(item)) {
      continue;
    }
    const auto directory = canonicalDirectory(item);
    if (directory.isEmpty() || withinAny(roots, directory)) {
      continue;
    }
    const QFileInfo git(QDir(directory).filePath(QStringLiteral("git")));
    const auto executable = git.canonicalFilePath();
    if (executable.isEmpty() || withinAny(roots, executable) || !nativeProgram(executable)) {
      continue;
    }
    environment.insert(QStringLiteral("PATH"), directory);
    environment.insert(QStringLiteral("GIT_CONFIG_GLOBAL"), QProcess::nullDevice());
    environment.insert(QStringLiteral("GIT_CONFIG_NOSYSTEM"), QStringLiteral("1"));
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    return environment;
  }
  error = QStringLiteral("A native Git executable outside the analyzed repository is required.");
  return environment;
}

struct Command {
  QString program;
  QString workingDirectory;
  QStringList arguments;
  QProcessEnvironment environment;
};

class ExperimentPanel final : public QWidget {
public:
  explicit ExperimentPanel(QWidget *parent) : QWidget(parent), process_(this) {
    setObjectName(QStringLiteral("experimentsPanel"));
    buildUi();
    connect(&process_, &QProcess::started, this, [this] { process_.closeWriteChannel(); });
    connect(&process_, &QProcess::readyReadStandardOutput, this, [this] { collect(false); });
    connect(&process_, &QProcess::readyReadStandardError, this, [this] { collect(true); });
    connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart) {
        finish(QStringLiteral("Could not start the experiment: %1").arg(process_.errorString()));
      }
    });
    connect(&process_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus exit) {
              collect(false);
              collect(true);
              if (stop_ == Stop::outputLimit) {
                finish(QStringLiteral("Stopped at the 128 KiB output limit. A prefix is shown."));
              } else if (stop_ == Stop::cancelled) {
                finish(QStringLiteral("Cancelled. Output may be partial."));
              } else if (exit == QProcess::CrashExit) {
                finish(QStringLiteral("The experiment process ended unexpectedly."));
              } else if (code != 0) {
                finish(QStringLiteral("The experiment exited with code %1.").arg(code));
              } else {
                finish(QStringLiteral("Experiment complete."));
              }
            });
    rebuildForm();
  }

  ~ExperimentPanel() override {
    disconnect(&process_, nullptr, this, nullptr);
    if (process_.state() != QProcess::NotRunning) {
      process_.kill();
      process_.waitForFinished(250);
    }
  }

private:
  const Experiment &selected() const {
    return catalog.at(static_cast<std::size_t>(tool_->currentIndex()));
  }

  void buildUi() {
    auto *layout = new QVBoxLayout(this);
    auto *installLabel =
        new QLabel(QStringLiteral("Choose a trusted experiment install. Each run starts its native "
                                  "tool with the inputs below."));
    installLabel->setWordWrap(true);
    layout->addWidget(installLabel);
    install_ = new QLineEdit;
    install_->setObjectName(QStringLiteral("experimentInstall"));
    install_->setAccessibleName(QStringLiteral("Trusted experiment installation"));
    install_->setPlaceholderText(QStringLiteral("Directory containing build/ and experiments/"));
    layout->addWidget(directoryRow(install_, QStringLiteral("Choose trusted experiment install")));

    auto *controls = new QHBoxLayout;
    tool_ = new QComboBox;
    tool_->setObjectName(QStringLiteral("experimentSelector"));
    tool_->setAccessibleName(QStringLiteral("Experiment"));
    for (const auto &experiment : catalog) {
      tool_->addItem(QString::fromUtf8(experiment.name));
    }
    controls->addWidget(tool_, 1);
    demo_ = new QPushButton(QStringLiteral("Use demo inputs"));
    demo_->setObjectName(QStringLiteral("experimentDemo"));
    controls->addWidget(demo_);
    run_ = new QPushButton(QStringLiteral("Run experiment"));
    run_->setObjectName(QStringLiteral("experimentRun"));
    controls->addWidget(run_);
    cancel_ = new QPushButton(QStringLiteral("Cancel"));
    cancel_->setObjectName(QStringLiteral("experimentCancel"));
    cancel_->setEnabled(false);
    controls->addWidget(cancel_);
    layout->addLayout(controls);

    description_ = new QLabel;
    description_->setWordWrap(true);
    layout->addWidget(description_);
    formHost_ = new QWidget;
    formLayout_ = new QVBoxLayout(formHost_);
    formLayout_->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(formHost_);

    status_ = new QLabel(QStringLiteral("Choose an installation and enter inputs."));
    status_->setObjectName(QStringLiteral("experimentStatus"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    layout->addWidget(status_);

    tabs_ = new QTabWidget;
    output_ = resultPane(QStringLiteral("experimentOutput"));
    output_->setAccessibleName(QStringLiteral("Experiment output"));
    diagnostics_ = resultPane(QStringLiteral("experimentDiagnostics"));
    diagnostics_->setAccessibleName(QStringLiteral("Experiment diagnostics"));
    tabs_->addTab(output_, QStringLiteral("Output"));
    tabs_->addTab(diagnostics_, QStringLiteral("Diagnostics"));
    layout->addWidget(tabs_, 1);

    connect(tool_, &QComboBox::currentIndexChanged, this, [this] { rebuildForm(); });
    connect(demo_, &QPushButton::clicked, this, [this] { useDemo(); });
    connect(run_, &QPushButton::clicked, this, [this] { run(); });
    connect(cancel_, &QPushButton::clicked, this, [this] {
      if (running_ && stop_ == Stop::none) {
        stop_ = Stop::cancelled;
        cancel_->setEnabled(false);
        status_->setText(QStringLiteral("Cancelling…"));
        process_.kill();
      }
    });
  }

  QWidget *directoryRow(QLineEdit *edit, const QString &title) {
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(edit, 1);
    auto *browse = new QPushButton(QStringLiteral("Browse…"));
    browse->setAccessibleName(title);
    layout->addWidget(browse);
    connect(browse, &QPushButton::clicked, this, [this, edit, title] {
      const auto chosen = QFileDialog::getExistingDirectory(this, title, edit->text());
      if (!chosen.isEmpty()) {
        edit->setText(chosen);
      }
    });
    return row;
  }

  static QPlainTextEdit *resultPane(const QString &objectName) {
    auto *pane = new QPlainTextEdit;
    pane->setObjectName(objectName);
    pane->setReadOnly(true);
    pane->setLineWrapMode(QPlainTextEdit::NoWrap);
    pane->setUndoRedoEnabled(false);
    return pane;
  }

  QLineEdit *edit(const QString &key, const QString &label) {
    auto *field = new QLineEdit;
    field->setObjectName(QStringLiteral("experiment") + key);
    field->setAccessibleName(label);
    texts_.insert(key, field);
    return field;
  }

  QSpinBox *number(const QString &key, const QString &label, int first, int last, int value) {
    auto *field = new QSpinBox;
    field->setObjectName(QStringLiteral("experiment") + key);
    field->setAccessibleName(label);
    field->setRange(first, last);
    field->setValue(value);
    if (first == 0) {
      field->setSpecialValueText(QStringLiteral("Any"));
    }
    numbers_.insert(key, field);
    return field;
  }

  void textInput(QFormLayout &form, const QString &key, const QString &label,
                 bool directory = false) {
    auto *field = edit(key, label);
    form.addRow(label, directory ? directoryRow(field, label) : static_cast<QWidget *>(field));
  }

  void coordinates(QFormLayout &form, const QString &key, const QString &name,
                   bool optional = false) {
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    if (!optional) {
      auto *path = edit(key + QStringLiteral("Path"), name + QStringLiteral(" path"));
      path->setPlaceholderText(QStringLiteral("Index-relative path"));
      layout->addWidget(path, 1);
    }
    const auto minimum = optional ? 0 : 1;
    constexpr auto maximum = std::numeric_limits<int>::max();
    auto *line = number(key + QStringLiteral("Line"), name + QStringLiteral(" line"), minimum,
                        maximum, minimum);
    auto *column = number(key + QStringLiteral("Column"),
                          name + QStringLiteral(" UTF-8 byte column"), minimum, maximum, minimum);
    layout->addWidget(new QLabel(QStringLiteral("Line")));
    layout->addWidget(line);
    layout->addWidget(new QLabel(QStringLiteral("Byte column")));
    layout->addWidget(column);
    form.addRow(name, row);
  }

  void rebuildForm() {
    delete form_;
    texts_.clear();
    numbers_.clear();
    form_ = new QWidget;
    auto *layout = new QFormLayout(form_);
    layout->setContentsMargins(0, 0, 0, 0);
    formLayout_->addWidget(form_);
    const auto &spec = selected();
    description_->setText(QString::fromUtf8(spec.help));
    output_->clear();
    diagnostics_->clear();
    tabs_->setCurrentWidget(output_);
    status_->setText(QStringLiteral("Choose an installation and enter inputs."));
    demo_->setEnabled(*spec.demoRoot != '\0');
    if (spec.tool == Tool::retarget) {
      textInput(*layout, QStringLiteral("Before"), QStringLiteral("Before snapshot"), true);
      textInput(*layout, QStringLiteral("After"), QStringLiteral("After snapshot"), true);
      return;
    }
    textInput(*layout, QStringLiteral("Repository"), QStringLiteral("Source directory"), true);
    switch (spec.tool) {
    case Tool::siblings:
    case Tool::shapes:
      textInput(*layout, QStringLiteral("DefinitionPath"), QStringLiteral("Definition file"));
      textInput(*layout, QStringLiteral("Function"), QStringLiteral("Function name"));
      if (spec.tool == Tool::shapes) {
        coordinates(*layout, QStringLiteral("Definition"), QStringLiteral("Definition location"),
                    true);
      }
      break;
    case Tool::routes:
      coordinates(*layout, QStringLiteral("Start"), QStringLiteral("Start definition"));
      coordinates(*layout, QStringLiteral("Destination"), QStringLiteral("Destination definition"));
      coordinates(*layout, QStringLiteral("Exclude"), QStringLiteral("Waypoint to exclude"));
      break;
    case Tool::explain:
      coordinates(*layout, QStringLiteral("Call"), QStringLiteral("Call site"));
      break;
    case Tool::anchor:
      coordinates(*layout, QStringLiteral("Definition"), QStringLiteral("Definition"));
      break;
    case Tool::companions:
      textInput(*layout, QStringLiteral("FocusPath"), QStringLiteral("Focus file"));
      textInput(*layout, QStringLiteral("Base"), QStringLiteral("Base commit or ref"));
      textInput(*layout, QStringLiteral("Tip"), QStringLiteral("Tip commit or ref"));
      layout->addRow(
          QStringLiteral("History limit"),
          number(QStringLiteral("MaxCommits"), QStringLiteral("History limit"), 1, 500, 200));
      layout->addRow(
          QStringLiteral("Focus threshold"),
          number(QStringLiteral("MaxFocusFiles"), QStringLiteral("Focus threshold"), 2, 20, 5));
      break;
    case Tool::coverage:
      textInput(*layout, QStringLiteral("Callee"), QStringLiteral("Exact written callee"));
      layout->addRow(
          QStringLiteral("Rows per page"),
          number(QStringLiteral("PageSize"), QStringLiteral("Rows per page"), 1, 1000, 1000));
      break;
    case Tool::retarget:
      break;
    }
  }

  void fillLocation(const QString &key, const QString &path, int line, int column) {
    texts_.value(key + QStringLiteral("Path"))->setText(path);
    numbers_.value(key + QStringLiteral("Line"))->setValue(line);
    numbers_.value(key + QStringLiteral("Column"))->setValue(column);
  }

  void useDemo() {
    const auto &spec = selected();
    const auto root = canonicalDirectory(install_->text());
    if (root.isEmpty() || *spec.demoRoot == '\0') {
      status_->setText(QStringLiteral("Choose a trusted experiment install first."));
      return;
    }
    const auto demoPath = QDir(root).filePath(QString::fromLatin1(spec.demoRoot));
    if (canonicalDirectory(demoPath) != demoPath) {
      status_->setText(QStringLiteral("This install has no matching demo fixture."));
      return;
    }
    texts_.value(QStringLiteral("Repository"))->setText(demoPath);
    switch (spec.tool) {
    case Tool::siblings:
      texts_.value(QStringLiteral("DefinitionPath"))->setText(QStringLiteral("badge.py"));
      texts_.value(QStringLiteral("Function"))->setText(QStringLiteral("make_label"));
      break;
    case Tool::shapes:
      texts_.value(QStringLiteral("DefinitionPath"))->setText(QStringLiteral("labels.py"));
      texts_.value(QStringLiteral("Function"))->setText(QStringLiteral("label"));
      numbers_.value(QStringLiteral("DefinitionLine"))->setValue(0);
      numbers_.value(QStringLiteral("DefinitionColumn"))->setValue(0);
      break;
    case Tool::routes:
      fillLocation(QStringLiteral("Start"), QStringLiteral("page.py"), 7, 1);
      fillLocation(QStringLiteral("Destination"), QStringLiteral("canvas.py"), 1, 1);
      fillLocation(QStringLiteral("Exclude"), QStringLiteral("fresh.py"), 4, 1);
      break;
    case Tool::explain:
      fillLocation(QStringLiteral("Call"), QStringLiteral("calls.js"), 4, 31);
      break;
    case Tool::anchor:
      fillLocation(QStringLiteral("Definition"), QStringLiteral("lib.js"), 9, 8);
      break;
    case Tool::coverage:
      texts_.value(QStringLiteral("Callee"))->setText(QStringLiteral("format"));
      numbers_.value(QStringLiteral("PageSize"))->setValue(2);
      break;
    case Tool::retarget:
    case Tool::companions:
      break;
    }
    status_->setText(QStringLiteral("Demo inputs filled. Run the experiment when ready."));
  }

  QString text(const QString &key) const { return texts_.value(key)->text(); }

  QString numeric(const QString &key) const {
    return QString::number(numbers_.value(key)->value());
  }

  QString location(const QString &key) const {
    return text(key + QStringLiteral("Path")) + u':' + numeric(key + QStringLiteral("Line")) +
           u':' + numeric(key + QStringLiteral("Column"));
  }

  std::optional<QStringList> arguments(const Experiment &spec, const QString &root,
                                       const QStringList &directories, QString &error) const {
    if (spec.tool == Tool::retarget) {
      return directories;
    }
    for (auto field = texts_.cbegin(); field != texts_.cend(); ++field) {
      const auto value = field.value()->text();
      if (value.isEmpty() || value.contains(QChar::Null)) {
        error = QStringLiteral("Enter a valid value for %1.").arg(field.value()->accessibleName());
        return std::nullopt;
      }
      if (field.key().endsWith(QStringLiteral("Path")) && !relativeSourcePath(value)) {
        error = QStringLiteral("%1 must be an exact index-relative path.")
                    .arg(field.value()->accessibleName());
        return std::nullopt;
      }
    }

    QStringList args = directories;
    switch (spec.tool) {
    case Tool::siblings:
    case Tool::shapes: {
      QFile sql(installedFile(root, spec.sql));
      if (!sql.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("The selected install is missing the experiment’s SQL file.");
        return std::nullopt;
      }
      const auto query = sql.read(maxSqlBytes + 1);
      if (query.isEmpty() || query.size() > maxSqlBytes || query.contains('\0') ||
          sql.error() != QFileDevice::NoError) {
        error = QStringLiteral("The experiment SQL file could not be read within its size limit.");
        return std::nullopt;
      }
      args << QStringLiteral("-q") << QString::fromUtf8(query);
      const auto path = text(QStringLiteral("DefinitionPath"));
      const auto function = text(QStringLiteral("Function"));
      if (spec.tool == Tool::siblings) {
        args << QStringLiteral("--param") << textBinding(QStringLiteral("origin_path"), path)
             << QStringLiteral("--param")
             << textBinding(QStringLiteral("origin_function"), function);
      } else {
        const auto line = numeric(QStringLiteral("DefinitionLine"));
        const auto column = numeric(QStringLiteral("DefinitionColumn"));
        if (line == QStringLiteral("0") && column != QStringLiteral("0")) {
          error = QStringLiteral("Enter a definition line before adding a byte column.");
          return std::nullopt;
        }
        args << QStringLiteral("--param") << textBinding(QStringLiteral("definition_file"), path)
             << QStringLiteral("--param")
             << textBinding(QStringLiteral("definition_name"), function)
             << QStringLiteral("--param")
             << QStringLiteral("definition_line=") +
                    (line == QStringLiteral("0") ? QStringLiteral("null") : line)
             << QStringLiteral("--param")
             << QStringLiteral("definition_column=") +
                    (column == QStringLiteral("0") ? QStringLiteral("null") : column);
      }
      break;
    }
    case Tool::routes:
      args << location(QStringLiteral("Start")) << location(QStringLiteral("Destination"))
           << location(QStringLiteral("Exclude"));
      break;
    case Tool::explain:
      args << location(QStringLiteral("Call"));
      break;
    case Tool::anchor:
      args << text(QStringLiteral("DefinitionPath")) << numeric(QStringLiteral("DefinitionLine"))
           << numeric(QStringLiteral("DefinitionColumn"));
      break;
    case Tool::companions:
      args << text(QStringLiteral("FocusPath")) << text(QStringLiteral("Base"))
           << text(QStringLiteral("Tip")) << numeric(QStringLiteral("MaxCommits"))
           << numeric(QStringLiteral("MaxFocusFiles"));
      break;
    case Tool::coverage:
      args << text(QStringLiteral("Callee")) << numeric(QStringLiteral("PageSize"));
      break;
    case Tool::retarget:
      break;
    }
    return args;
  }

  std::optional<Command> command(QString &error) const {
    const auto &spec = selected();
    const auto root = canonicalDirectory(install_->text());
    if (root.isEmpty()) {
      error = QStringLiteral("Choose an existing, trusted experiment installation.");
      return std::nullopt;
    }
    QStringList subject;
    if (spec.tool == Tool::retarget) {
      subject << canonicalDirectory(text(QStringLiteral("Before")))
              << canonicalDirectory(text(QStringLiteral("After")));
    } else {
      subject << canonicalDirectory(text(QStringLiteral("Repository")));
    }
    if (subject.contains(QString{})) {
      error = QStringLiteral("Choose an existing directory for each source input.");
      return std::nullopt;
    }
    if (withinAny(subject, root)) {
      error = QStringLiteral("Choose an experiment installation outside the analyzed directories.");
      return std::nullopt;
    }
    const QString executable = installedFile(root, spec.program);
    if (!nativeProgram(executable)) {
      error = QStringLiteral("This installation is missing the expected native executable: %1")
                  .arg(QString::fromLatin1(spec.program));
      return std::nullopt;
    }
    const auto args = arguments(spec, root, subject, error);
    if (!args) {
      return std::nullopt;
    }
    const auto environment = environmentFor(subject, spec.tool == Tool::companions, error);
    if (!error.isEmpty()) {
      return std::nullopt;
    }
    return Command{executable, root, *args, environment};
  }

  void run() {
    if (running_) {
      return;
    }
    output_->clear();
    diagnostics_->clear();
    tabs_->setCurrentWidget(output_);
    QString error;
    const auto launch = command(error);
    if (!launch) {
      status_->setText(error);
      return;
    }
    stdout_.clear();
    stderr_.clear();
    stop_ = Stop::none;
    running_ = true;
    install_->setText(launch->workingDirectory);
    status_->setText(QStringLiteral("Running experiment…"));
    setControls(false);
    process_.setProcessEnvironment(launch->environment);
    process_.setWorkingDirectory(launch->workingDirectory);
    process_.setProgram(launch->program);
    process_.setArguments(launch->arguments);
    process_.start(QIODevice::ReadWrite);
  }

  void collect(bool diagnostics) {
    process_.setReadChannel(diagnostics ? QProcess::StandardError : QProcess::StandardOutput);
    auto &destination = diagnostics ? stderr_ : stdout_;
    const qsizetype remaining = maxOutputBytes - stdout_.size() - stderr_.size();
    destination.append(process_.read(remaining));
    if (process_.bytesAvailable() > 0) {
      if (stop_ == Stop::none) {
        stop_ = Stop::outputLimit;
      }
      process_.closeReadChannel(QProcess::StandardOutput);
      process_.closeReadChannel(QProcess::StandardError);
      if (process_.state() != QProcess::NotRunning) {
        process_.kill();
      }
    }
  }

  void finish(const QString &message) {
    running_ = false;
    output_->setPlainText(QString::fromUtf8(stdout_));
    diagnostics_->setPlainText(QString::fromUtf8(stderr_));
    if (stdout_.isEmpty() && !stderr_.isEmpty()) {
      tabs_->setCurrentWidget(diagnostics_);
    }
    status_->setText(message);
    setControls(true);
  }

  void setControls(bool enabled) {
    install_->parentWidget()->setEnabled(enabled);
    tool_->setEnabled(enabled);
    demo_->setEnabled(enabled && *selected().demoRoot != '\0');
    formHost_->setEnabled(enabled);
    run_->setEnabled(enabled);
    cancel_->setEnabled(!enabled);
  }

  QProcess process_;
  QLineEdit *install_ = nullptr;
  QComboBox *tool_ = nullptr;
  QPushButton *demo_ = nullptr;
  QPushButton *run_ = nullptr;
  QPushButton *cancel_ = nullptr;
  QLabel *description_ = nullptr;
  QLabel *status_ = nullptr;
  QWidget *formHost_ = nullptr;
  QVBoxLayout *formLayout_ = nullptr;
  QWidget *form_ = nullptr;
  QTabWidget *tabs_ = nullptr;
  QPlainTextEdit *output_ = nullptr;
  QPlainTextEdit *diagnostics_ = nullptr;
  QHash<QString, QLineEdit *> texts_;
  QHash<QString, QSpinBox *> numbers_;
  QByteArray stdout_;
  QByteArray stderr_;
  Stop stop_ = Stop::none;
  bool running_ = false;
};
} // namespace

QWidget *makeExperiments(QWidget *parent) { return new ExperimentPanel(parent); }

} // namespace sq::gui
