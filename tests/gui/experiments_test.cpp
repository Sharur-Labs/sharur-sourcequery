#include "experiments.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void write(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(),
          "Could not write synthetic fixture");
}

template <typename Widget> Widget &control(QWidget &panel, const char *name) {
  auto *widget = panel.findChild<Widget *>(QString::fromLatin1(name));
  require(widget != nullptr, name);
  return *widget;
}

void text(QWidget &panel, const char *name, const QString &value) {
  control<QLineEdit>(panel, name).setText(value);
}

QString status(QWidget &panel) { return control<QLabel>(panel, "experimentStatus").text(); }

QString output(QWidget &panel) {
  return control<QPlainTextEdit>(panel, "experimentOutput").toPlainText();
}

QString diagnostics(QWidget &panel) {
  return control<QPlainTextEdit>(panel, "experimentDiagnostics").toPlainText();
}

void select(QWidget &panel, int tool) {
  control<QComboBox>(panel, "experimentSelector").setCurrentIndex(tool);
}

void waitForRun(QWidget &panel) {
  auto &run = control<QPushButton>(panel, "experimentRun");
  require(QTest::qWaitFor([&] { return run.isEnabled(); }, 5000), "Experiment did not finish");
}

void run(QWidget &panel) {
  control<QPushButton>(panel, "experimentRun").click();
  waitForRun(panel);
}

void successful(QWidget &panel, const QString &expected) {
  run(panel);
  if (status(panel) != QStringLiteral("Experiment complete.") ||
      !output(panel).contains(expected)) {
    std::cerr << "Status: " << status(panel).toStdString() << '\n'
              << "Output: " << output(panel).left(400).toStdString() << '\n'
              << "Diagnostics: " << diagnostics(panel).left(400).toStdString() << '\n';
    throw std::runtime_error("Unexpected native experiment result");
  }
}

void demo(QWidget &panel, int tool, const QString &expected) {
  select(panel, tool);
  auto &button = control<QPushButton>(panel, "experimentDemo");
  require(button.isEnabled(), "Expected bundled demo to be enabled");
  button.click();
  require(output(panel).isEmpty() && status(panel).contains(QStringLiteral("Demo inputs filled")),
          "Demo should fill inputs without starting a process");
  successful(panel, expected);
}

QByteArray git(const QString &root, const QStringList &arguments) {
  const auto program = QStandardPaths::findExecutable(QStringLiteral("git"));
  require(!program.isEmpty(), "Fixture needs Git");
  QProcess process;
  QStringList args{QStringLiteral("-C"), root,
                   QStringLiteral("-c"), QStringLiteral("user.name=Experiment Fixture"),
                   QStringLiteral("-c"), QStringLiteral("user.email=fixture@example.invalid"),
                   QStringLiteral("-c"), QStringLiteral("commit.gpgsign=false"),
                   QStringLiteral("-c"), QStringLiteral("core.hooksPath=/dev/null")};
  args.append(arguments);
  auto environment = QProcessEnvironment::systemEnvironment();
  for (const auto &name : environment.keys()) {
    if (name.startsWith(QStringLiteral("GIT_"))) {
      environment.remove(name);
    }
  }
  process.setProcessEnvironment(environment);
  process.start(program, args);
  require(process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
              process.exitCode() == 0,
          "Git could not construct synthetic history");
  return process.readAllStandardOutput().trimmed();
}

void snapshots(QWidget &panel, const QDir &root) {
  const auto before = root.filePath(QStringLiteral("before snapshot"));
  const auto after = root.filePath(QStringLiteral("after ; snapshot"));
  require(root.mkpath(before) && root.mkpath(after), "Could not create snapshot pair");
  for (const auto &folder : {before, after}) {
    const auto first = folder == before ? "morning" : "evening";
    write(QDir(folder).filePath(QStringLiteral("app.js")),
          QByteArrayLiteral("import { render } from './") + first +
              QByteArrayLiteral(".js';\n"
                                "export function preview() { return render('Mira'); }\n"));
    write(QDir(folder).filePath(QStringLiteral("morning.js")),
          "export function render(name) { return 'Morning ' + name; }\n");
    write(QDir(folder).filePath(QStringLiteral("evening.js")),
          "export function render(name) { return 'Evening ' + name; }\n");
  }
  select(panel, 2);
  text(panel, "experimentBefore", before);
  text(panel, "experimentAfter", after);
  successful(panel, QStringLiteral("Retargeted\tapp.js:2:36\trender"));
}

void history(QWidget &panel, const QDir &root) {
  const auto repo = root.filePath(QStringLiteral("history with spaces"));
  require(root.mkpath(repo + QStringLiteral("/greeting cards")),
          "Could not create history fixture");
  git(repo, {QStringLiteral("init"), QStringLiteral("-q")});
  const auto compose = QDir(repo).filePath(QStringLiteral("greeting cards/compose.js"));
  const auto labels = QDir(repo).filePath(QStringLiteral("greeting cards/labels.js"));
  auto compose_text = QByteArrayLiteral("import { label } from './labels.js';\n"
                                        "export function compose(name) { return label(name); }\n");
  auto label_text = QByteArrayLiteral("export function label(name) { return name; }\n");
  write(compose, compose_text);
  write(labels, label_text);
  git(repo, {QStringLiteral("add"), QStringLiteral("--"), QStringLiteral(".")});
  git(repo, {QStringLiteral("commit"), QStringLiteral("-qm"), QStringLiteral("Initial")});
  const auto base = git(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  for (const auto *revision : {"// first\n", "// second\n"}) {
    compose_text.append(revision);
    label_text.append(revision);
    write(compose, compose_text);
    write(labels, label_text);
    git(repo, {QStringLiteral("commit"), QStringLiteral("-qam"), QStringLiteral("Update labels")});
  }
  const auto tip = git(repo, {QStringLiteral("rev-parse"), QStringLiteral("HEAD")});
  select(panel, 6);
  text(panel, "experimentRepository", repo);
  text(panel, "experimentFocusPath", QStringLiteral("greeting cards/compose.js"));
  text(panel, "experimentBase", QString::fromLatin1(base));
  text(panel, "experimentTip", QString::fromLatin1(tip));
  successful(panel, QStringLiteral("greeting cards/labels.js (2 focused commits)"));
}

void verifyPortfolio(const QString &install, const QDir &scratch) {
  std::unique_ptr<QWidget> panel(sq::gui::makeExperiments());
  text(*panel, "experimentInstall", install);
  demo(*panel, 0, QStringLiteral("buildBadge"));
  demo(*panel, 1, QStringLiteral("2:prefix, 3:suffix"));
  snapshots(*panel, scratch);
  demo(*panel, 3, QStringLiteral("Shortest modeled route avoiding fresh"));
  demo(*panel, 4, QStringLiteral("target: label at choices.js:1:8"));
  demo(*panel, 5, QStringLiteral("fallback\t0\tresolved"));
  history(*panel, scratch);
  demo(*panel, 7, QStringLiteral("direct.js\t4\t10\tpreview\tformat"));
  require(diagnostics(*panel).contains(QStringLiteral("Page 1: 2 returned")) &&
              diagnostics(*panel).contains(QStringLiteral("Returned: 3 of 3 indexed matches")),
          "Coverage diagnostics did not retain exact paging evidence");
  std::cout << "All eight portfolio tools ran with real native fixture evidence.\n";
}

void installHelper(const QDir &root) {
  require(root.mkpath(QStringLiteral("build")), "Could not create synthetic install");
  const auto exe = root.filePath(QStringLiteral("build/coverage"));
  require(QFile::copy(QApplication::applicationFilePath(), exe),
          "Could not copy native test helper");
  require(QFile::setPermissions(exe, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                         QFileDevice::ExeOwner),
          "Could not set test helper permission");
}

void verifyControls(const QDir &root) {
  const auto subject = root.filePath(QStringLiteral("subject with spaces ; $HOME"));
  const auto nested = QDir(subject).filePath(QStringLiteral("nested tools"));
  const auto install = root.filePath(QStringLiteral("trusted tools"));
  require(root.mkpath(subject), "Could not create synthetic subject directory");
  installHelper(QDir(install));
  installHelper(QDir(nested));

  std::unique_ptr<QWidget> panel(sq::gui::makeExperiments());
  select(*panel, 7);
  text(*panel, "experimentRepository", subject);
  text(*panel, "experimentInstall", nested);
  text(*panel, "experimentCallee", QStringLiteral("echo"));
  run(*panel);
  require(status(*panel).contains(QStringLiteral("outside the analyzed directories")) &&
              output(*panel).isEmpty(),
          "A tool from inside the analyzed tree was accepted");

  const auto invalid = root.filePath(QStringLiteral("bad executable"));
  require(root.mkpath(invalid + QStringLiteral("/build")),
          "Could not create shell control fixture");
  const auto shell = QDir(invalid).filePath(QStringLiteral("build/coverage"));
  write(shell, "#!/bin/sh\nprintf 'unexpected launch\\n'\n");
  require(QFile::setPermissions(shell, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                           QFileDevice::ExeOwner),
          "Could not make shell control executable");
  text(*panel, "experimentInstall", invalid);
  run(*panel);
  require(status(*panel).contains(QStringLiteral("expected native executable")) &&
              output(*panel).isEmpty(),
          "A shell program was accepted instead of a native tool");

  text(*panel, "experimentInstall", install);
  const auto literal = QStringLiteral("value ; $(literal) ' quoted");
  text(*panel, "experimentCallee", literal);
  successful(*panel, subject + u'\n' + literal);

  text(*panel, "experimentCallee", QStringLiteral("fail"));
  run(*panel);
  require(status(*panel).contains(QStringLiteral("code 7")) &&
              diagnostics(*panel) == QStringLiteral("Fixture diagnostic\n"),
          "Nonzero exit or diagnostics were lost");

  text(*panel, "experimentCallee", QStringLiteral("flood"));
  run(*panel);
  require(status(*panel).contains(QStringLiteral("output limit")) &&
              output(*panel).size() == 128 * 1024,
          "Output cap did not keep the expected prefix");

  text(*panel, "experimentCallee", QStringLiteral("pause"));
  control<QPushButton>(*panel, "experimentRun").click();
  auto &cancel = control<QPushButton>(*panel, "experimentCancel");
  require(cancel.isEnabled(), "Cancel was not enabled during a run");
  QTest::qWait(50);
  cancel.click();
  waitForRun(*panel);
  require(status(*panel).contains(QStringLiteral("Cancelled")) && !cancel.isEnabled(),
          "The cancelled process did not return to idle");
  std::cout << "Experiment install validation, literal argv, diagnostics, output cap and "
               "cancellation passed.\n";
}

} // namespace

int main(int argc, char **argv) {
  // A native helper executable for tests of real QProcess argument handling.
  if (argc == 4) {
    const std::string_view operation = argv[2];
    if (operation == "fail") {
      std::cerr << "Fixture diagnostic\n";
      return 7;
    }
    if (operation == "flood") {
      std::cout << std::string(256 * 1024, 'x');
      return 0;
    }
    if (operation == "pause") {
      QThread::sleep(20);
      return 0;
    }
    std::cout << argv[1] << '\n' << argv[2] << '\n';
    return 0;
  }
  QApplication app(argc, argv);
  try {
    QTemporaryDir scratch;
    require(scratch.isValid(), "Could not create synthetic test directory");
    verifyControls(QDir(scratch.path()));
    if (argc == 2) {
      verifyPortfolio(QString::fromLocal8Bit(argv[1]), QDir(scratch.path()));
    } else {
      std::cout << "Pass an installed portfolio directory to exercise all eight native tools.\n";
    }
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
