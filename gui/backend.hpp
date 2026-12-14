#pragma once

#include <QByteArray>
#include <QString>

#include <memory>
#include <vector>

namespace sq::gui {

struct Location {
  QString path;
  int line = 0;
  int column = 0;
};

struct Parameter {
  QString name;
  QString function;
  Location location;
  int position = 0;
};

struct Function {
  QString name;
  Location location;
  std::vector<Parameter> parameters;
};

struct File {
  QString path;
  QString language;
  std::vector<Function> functions;
  QByteArray digest;
};

struct Workspace {
  QString root;
  std::vector<File> files;
  QString warnings;
};

struct TraceNode {
  QString name;
  QString callee;
  QString argument;
  QString via;
  QString status;
  QString breadcrumbs;
  Location location;
  Location target;
  int argumentPosition = 0;
  std::vector<TraceNode> children;
};

struct TraceResult {
  TraceNode root;
  bool truncated = false;
  bool limited = false;
};

class Backend {
public:
  virtual ~Backend() = default;
  virtual Workspace index(const QString &directory) = 0;
  virtual TraceResult trace(const Parameter &parameter, int depth) = 0;
};

std::unique_ptr<Backend> makeBackend();

} // namespace sq::gui
