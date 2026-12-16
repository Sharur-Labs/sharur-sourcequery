#pragma once

#include "backend.hpp"
#include "map_scene.hpp"

#include <QThreadPool>
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace sq::gui {
class MapCanvas;

class CodeMap final : public QWidget {
public:
  explicit CodeMap(QWidget *parent);
  ~CodeMap() override;
  void setSnapshot(std::shared_ptr<const QuerySnapshot> snapshot);
  std::function<void(const Location &)> onOpen;

protected:
  void showEvent(QShowEvent *event) override;

private:
  void rebuild();
  void select(QString key);
  void activate(const QString &key);
  void listLinks(const QString &key);
  void remember();
  void search();
  void openMatch();
  Location location() const;

  QThreadPool workers_;
  quint64 revision_ = 0;
  std::shared_ptr<const QuerySnapshot> snapshot_;
  std::shared_ptr<const CodeGraph> graph_;
  MapOptions options_;
  QString selected_;
  struct View { MapOptions options; QString selected; };
  QVector<View> history_;

  MapCanvas *canvas_;
  QLabel *caption_, *summary_, *status_, *title_, *detail_, *zoom_;
  QPushButton *back_, *overview_, *expand_, *source_, *copy_;
  QComboBox *hops_;
  QLineEdit *find_;
  QListWidget *matches_, *links_;
  QLabel *linksHeading_;
};
} // namespace sq::gui
