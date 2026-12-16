#pragma once

#include "../native/pack.hpp"
#include "../native/rules.hpp"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <atomic>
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
  Location declaration{};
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
  std::uint64_t generation = 0;
  PackCoverage coverage{};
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
  QStringList ruleLabels;
  std::vector<TraceNode> children;
};

struct TraceResult {
  TraceNode root;
};

class QuerySnapshot {
public:
  virtual ~QuerySnapshot() = default;
  [[nodiscard]] virtual std::unique_ptr<QueryEngine> reader() const = 0;
  [[nodiscard]] virtual const std::vector<Rule> &rules() const {
    static const std::vector<Rule> empty;
    return empty;
  }
};

class IndexCancellation {
public:
  bool cancel() {
    auto expected = State::pending;
    return state_.compare_exchange_strong(expected, State::cancelled);
  }

  [[nodiscard]] bool cancelled() const { return state_.load() == State::cancelled; }

  // Publication and cancellation race for the same pending state.
  bool tryPublish() {
    auto expected = State::pending;
    return state_.compare_exchange_strong(expected, State::published);
  }

private:
  enum class State { pending, cancelled, published };
  std::atomic<State> state_{State::pending};
};

class Backend {
public:
  virtual ~Backend() = default;
  virtual Workspace index(const QString &directory, IndexCancellation *cancellation = nullptr) = 0;
  virtual TraceResult trace(const Parameter &parameter) = 0;
  [[nodiscard]] virtual std::shared_ptr<const QuerySnapshot> snapshot() const { return {}; }
};

std::unique_ptr<Backend> makeBackend(QString cacheDirectory = {});

} // namespace sq::gui
