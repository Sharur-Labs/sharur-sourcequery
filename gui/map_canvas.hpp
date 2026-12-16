#pragma once

#include "map_scene.hpp"

#include <QFont>
#include <QPainterPath>
#include <QWidget>
#include <functional>

class QFocusEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;
class QWheelEvent;

namespace sq::gui {
class MapCanvas final : public QWidget {
public:
  explicit MapCanvas(QWidget *parent = nullptr);
  void setScene(MapScene scene);
  const MapScene &scene() const { return scene_; }
  void selectNode(const QString &key);
  void fit();
  void zoomBy(double factor);
  QPoint nodeCenter(const QString &key) const;
  int zoomPercent() const;
  std::function<void(QString)> onSelect;
  std::function<void(QString)> onActivate;
  std::function<void(int)> onZoom; // percent

protected:
  bool event(QEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void keyReleaseEvent(QKeyEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;

private:
  struct EdgeVisual {
    int from, to;
    int count;
    QPainterPath path;
    QRectF bounds;
    QPolygonF arrow;
    bool cycle;
  };

  QPointF mapFromScreen(QPointF pos) const;
  QPointF mapToScreen(QPointF pos) const;
  int nodeAt(QPointF pos) const;
  int navigationTarget(QPointF direction) const;
  void rebuildVisuals();
  void setSelection(int index, bool notify);
  void setHover(int index);
  void reveal(int index);
  void zoomAt(double factor, QPointF anchor);
  void finishPan();

  MapScene scene_;
  QHash<QString, int> nodeIndex_;
  QVector<EdgeVisual> edges_;
  QFont titleFont_, metadataFont_;
  QPointF offset_;
  double scale_ = 1.0;
  double fitScale_ = 1.0;
  int selected_ = -1;
  int hovered_ = -1;
  int pressed_ = -1;
  Qt::MouseButton dragButton_ = Qt::NoButton;
  QPointF pressPoint_, pressOffset_;
  bool panning_ = false;
  bool canPan_ = false;
  bool spaceHeld_ = false;
  bool spacePanned_ = false;
  bool fitted_ = true;
};
} // namespace sq::gui
