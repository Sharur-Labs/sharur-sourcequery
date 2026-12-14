#include "window.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  QApplication::setApplicationName(QStringLiteral("Sharur Sourcequery"));
  QApplication::setOrganizationName(QStringLiteral("Sharur"));
  QApplication::setDesktopFileName(QStringLiteral("sharur-sourcequery"));

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Explore parameter flow in a local source folder."));
  parser.addHelpOption();
  parser.addPositionalArgument(QStringLiteral("directory"),
                               QStringLiteral("Source folder to index on launch."),
                               QStringLiteral("[directory]"));
  parser.process(app);
  const auto paths = parser.positionalArguments();
  if (paths.size() > 1) {
    parser.showHelp(1);
  }

  sq::gui::applyAppearance();
  sq::gui::Window window(sq::gui::makeBackend());
  window.show();
  if (!paths.isEmpty()) {
    QTimer::singleShot(0, &window, [&window, path = paths.front()] { window.openWorkspace(path); });
  }
  return app.exec();
}
