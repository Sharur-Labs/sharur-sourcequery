#include "window.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>
#include <QStandardPaths>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);
  QApplication::setApplicationName(QStringLiteral("Sharur Sourcequery"));
  QApplication::setOrganizationName(QStringLiteral("Sharur"));
  QApplication::setDesktopFileName(QStringLiteral("sharur-sourcequery"));

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Explore parameter flow in a local source folder."));
  parser.addHelpOption();
  parser.addOption({QStringLiteral("cache-index"),
                    QStringLiteral("Reuse parsed records across launches. Stores source bytes in the user cache.")});
  parser.addPositionalArgument(QStringLiteral("directory"),
                               QStringLiteral("Source folder to index on launch."),
                               QStringLiteral("[directory]"));
  parser.process(app);
  const auto paths = parser.positionalArguments();
  if (paths.size() > 1) {
    parser.showHelp(1);
  }

  sq::gui::applyAppearance();
  QString cache;
  if (parser.isSet(QStringLiteral("cache-index"))) {
    cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
  }
  sq::gui::Window window(sq::gui::makeBackend(cache));
  window.show();
  if (!paths.isEmpty()) {
    QTimer::singleShot(0, &window, [&window, path = paths.front()] { window.openWorkspace(path); });
  }
  return app.exec();
}
