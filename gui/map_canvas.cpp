#include "map_canvas.hpp"

#include <QAccessible>
#include <QApplication>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QGestureEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QRadialGradient>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace sq::gui {
namespace {

const QColor background("#12161C");
const QColor grid("#252E39");
const QColor majorGrid("#303D48");
const QColor border("#2C3541");
const QColor light("#F1F4F7");
const QColor secondary("#A8B3C2");
const QColor ochre("#E7B366");
const QColor teal("#75D3C1");
const QColor blue("#A8BFFD");
const QColor cycleColor("#85739F");
constexpr double maxZoom = 3.0;
constexpr double minZoom = 0.2;

QFont canvasFont(const QString &family, int size, const QFont &fallback) {
  auto font = QFontDatabase::hasFamily(family) ? QFont(family) : fallback;
  font.setPixelSize(size);
  return font;
}

QColor accent(MapKind kind) {
  switch (kind) {
  case MapKind::folder:
    return ochre;
  case MapKind::file:
    return teal;
  case MapKind::function:
    return blue;
  }
  return secondary;
}

QColor translucent(QColor color, int alpha) {
  color.setAlpha(alpha);
  return color;
}

void drawGlyph(QPainter &painter, QPointF center, MapKind kind, QColor color) {
  painter.save();
  painter.translate(center);
  painter.setBrush(translucent(color, 23));
  painter.setPen(QPen(translucent(color, 59), 1));
  painter.drawRoundedRect(QRectF(-14, -14, 28, 28), 7, 7);
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));

  QPainterPath icon;
  switch (kind) {
  case MapKind::folder:
    icon.moveTo(-7, 5);
    icon.lineTo(-7, -5);
    icon.lineTo(-2, -5);
    icon.lineTo(0, -3);
    icon.lineTo(7, -3);
    icon.lineTo(7, 5);
    icon.closeSubpath();
    icon.moveTo(-7, 0);
    icon.lineTo(7, 0);
    break;
  case MapKind::file:
    icon.moveTo(-5, 7);
    icon.lineTo(-5, -7);
    icon.lineTo(1, -7);
    icon.lineTo(5, -3);
    icon.lineTo(5, 7);
    icon.closeSubpath();
    icon.moveTo(1, -7);
    icon.lineTo(1, -3);
    icon.lineTo(5, -3);
    icon.moveTo(-2, 1);
    icon.lineTo(2, 1);
    icon.moveTo(-2, 4);
    icon.lineTo(2, 4);
    break;
  case MapKind::function:
    icon.moveTo(-4, -3);
    icon.lineTo(-8, 0);
    icon.lineTo(-4, 3);
    icon.moveTo(4, -3);
    icon.lineTo(8, 0);
    icon.lineTo(4, 3);
    icon.moveTo(2, -6);
    icon.lineTo(-2, 6);
    break;
  }
  painter.drawPath(icon);
  painter.restore();
}

enum Side { left, right, top, bottom };

QPointF outward(Side side) {
  switch (side) {
  case left:
    return {-1, 0};
  case right:
    return {1, 0};
  case top:
    return {0, -1};
  case bottom:
    return {0, 1};
  }
  return {};
}

QPointF port(const QRectF &box, Side side, double offset) {
  switch (side) {
  case left:
    return {box.left(), box.center().y() + offset};
  case right:
    return {box.right(), box.center().y() + offset};
  case top:
    return {box.center().x() + offset, box.top()};
  case bottom:
    return {box.center().x() + offset, box.bottom()};
  }
  return {};
}

QPolygonF arrowAt(QPointF tip, QPointF direction) {
  const QPointF normal(-direction.y(), direction.x());
  return QPolygonF{tip, tip - direction * 8.5 + normal * 3.6,
                   tip - direction * 8.5 - normal * 3.6};
}

} // namespace

MapCanvas::MapCanvas(QWidget *parent)
    : QWidget(parent),
      titleFont_(canvasFont(QStringLiteral("Bricolage Grotesque"), 16, font())),
      metadataFont_(canvasFont(QStringLiteral("IBM Plex Mono"), 11,
                               QFontDatabase::systemFont(QFontDatabase::FixedFont))) {
  titleFont_.setWeight(QFont::DemiBold);
  setObjectName(QStringLiteral("mapCanvas"));
  setAccessibleName(tr("Code map"));
  setAccessibleDescription(tr("Use arrow keys to select a node, Enter to open it, "
                              "plus and minus to zoom, and Home to fit."));
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setAttribute(Qt::WA_OpaquePaintEvent);
  grabGesture(Qt::PinchGesture);
}

void MapCanvas::setScene(MapScene scene) {
  const bool hadNodes = !scene_.nodes.isEmpty();
  const auto key = selected_ < 0 ? QString() : scene_.nodes[selected_].key;
  const auto oldSize = scene_.bounds.size();
  scene_ = std::move(scene);
  if (scene_.bounds.isEmpty()) {
    for (const auto &node : scene_.nodes) {
      scene_.bounds = scene_.bounds.united(node.rect);
    }
    if (!scene_.bounds.isEmpty()) {
      scene_.bounds.adjust(-32, -32, 32, 32);
    }
  }
  hovered_ = -1;
  pressed_ = -1;
  selected_ = -1;
  finishPan();
  QToolTip::hideText();
  rebuildVisuals();
  setSelection(nodeIndex_.value(key, -1), false);
  if (fitted_ || !hadNodes || scene_.nodes.isEmpty() ||
      (!scene_.bounds.isEmpty() && !scene_.bounds.intersects(
          QRectF(mapFromScreen(QPointF()), mapFromScreen(QPointF(width(), height())))))) {
    fit();
  } else if (oldSize != scene_.bounds.size()) {
    reveal(selected_);
  }
  update();
}

void MapCanvas::rebuildVisuals() {
  nodeIndex_.clear();
  edges_.clear();
  nodeIndex_.reserve(scene_.nodes.size());
  edges_.reserve(scene_.edges.size());

  for (int index = 0; index < scene_.nodes.size(); ++index) {
    nodeIndex_.insert(scene_.nodes[index].key, index);
  }

  struct Connection {
    MapEdge edge;
    Side fromSide, toSide;
    double fromOffset = 0;
    double toOffset = 0;
    bool reverse;
  };
  struct Endpoint {
    int connection;
    bool from;
    double align;
  };
  QVector<Connection> connections;
  QVector<std::array<QVector<Endpoint>, 4>> ports(scene_.nodes.size());
  QSet<quint64> pairs;
  const auto pairId = [](int from, int to) {
    return (quint64(quint32(from)) << 32) | quint32(to);
  };
  for (const auto &edge : scene_.edges) {
    pairs.insert(pairId(edge.from, edge.to));
  }

  for (const auto &edge : scene_.edges) {
    if (edge.from < 0 || edge.to < 0 || edge.from >= scene_.nodes.size() ||
        edge.to >= scene_.nodes.size()) {
      continue;
    }
    if (edge.from == edge.to) {
      connections.append({edge, top, top, 0, 0, true});
      continue;
    }

    const auto &from = scene_.nodes[edge.from].rect;
    const auto &to = scene_.nodes[edge.to].rect;
    const auto delta = to.center() - from.center();
    const auto gapX = std::abs(delta.x()) - (from.width() + to.width()) / 2;
    const auto gapY = std::abs(delta.y()) - (from.height() + to.height()) / 2;
    const bool horizontal = gapX > 0 && (gapY <= 0 || gapX >= 0.48 * gapY);
    const auto a = horizontal ? (delta.x() >= 0 ? right : left)
                              : (delta.y() >= 0 ? bottom : top);
    const auto b = horizontal ? (delta.x() >= 0 ? left : right)
                              : (delta.y() >= 0 ? top : bottom);
    const int index = connections.size();
    connections.append({edge, a, b, 0, 0, pairs.contains(pairId(edge.to, edge.from))});
    ports[edge.from][a].append({index, true, horizontal ? to.center().y() : to.center().x()});
    ports[edge.to][b].append({index, false, horizontal ? from.center().y() : from.center().x()});
  }

  for (int node = 0; node < ports.size(); ++node) {
    for (int side = 0; side < int(ports[node].size()); ++side) {
      auto &endpoints = ports[node][side];
      std::stable_sort(endpoints.begin(), endpoints.end(), [side](auto a, auto b) {
        if (a.align != b.align) {
          return a.align < b.align;
        }
        // Reciprocal calls take opposite lanes at both endpoints.
        return a.from != b.from && a.from == (side == right || side == bottom);
      });
      const auto &box = scene_.nodes[node].rect;
      const auto dimension = side == left || side == right ? box.height() : box.width();
      const auto span = std::min(0.62 * dimension, 12.0 * (endpoints.size() - 1));
      for (int i = 0; i < endpoints.size(); ++i) {
        const auto &endpoint = endpoints[i];
        const auto offset = endpoints.size() > 1 ? span * (double(i) / (endpoints.size() - 1) - 0.5) : 0;
        auto &connection = connections[endpoint.connection];
        (endpoint.from ? connection.fromOffset : connection.toOffset) = offset;
      }
    }
  }

  for (const auto &link : connections) {
    const auto [from, to, count] = link.edge;
    const auto &source = scene_.nodes[from].rect;
    const auto &target = scene_.nodes[to].rect;
    const auto startNormal = outward(link.fromSide);
    const auto endNormal = outward(link.toSide);
    auto start = port(source, link.fromSide, link.fromOffset);
    auto end = port(target, link.toSide, link.toOffset);
    QPointF startControl, endControl;
    if (from == to) {
      start.setX(source.right() - 48);
      end.setX(source.right() - 20);
      startControl = start + QPointF(-23, -30);
      endControl = end + QPointF(11, -30);
    } else {
      const auto span = std::abs(QPointF::dotProduct(end - start, startNormal));
      const auto bend = std::clamp(span * 0.46, 23.0, 180.0);
      startControl = start + startNormal * bend;
      endControl = end + endNormal * bend;
    }

    QPainterPath path(start);
    path.cubicTo(startControl, endControl, end);
    auto arrowDirection = end - endControl;
    arrowDirection /= std::hypot(arrowDirection.x(), arrowDirection.y());
    const auto bounds = path.controlPointRect().adjusted(-18, -14, 18, 14);
    const auto arrow = arrowAt(end, arrowDirection);
    edges_.append({from, to, count, std::move(path), bounds, arrow, link.reverse});
  }
}

QPointF MapCanvas::mapFromScreen(QPointF pos) const { return (pos - offset_) / scale_; }

QPointF MapCanvas::mapToScreen(QPointF pos) const { return pos * scale_ + offset_; }

QPoint MapCanvas::nodeCenter(const QString &key) const {
  const int index = nodeIndex_.value(key, -1);
  return index < 0 ? QPoint(-1, -1) : mapToScreen(scene_.nodes[index].rect.center()).toPoint();
}

int MapCanvas::zoomPercent() const { return qRound(scale_ * 100); }

int MapCanvas::nodeAt(QPointF pos) const {
  const auto point = mapFromScreen(pos);
  for (qsizetype i = scene_.nodes.size(); i > 0; --i) {
    if (scene_.nodes[i - 1].rect.contains(point)) {
      return int(i - 1);
    }
  }
  return -1;
}

void MapCanvas::selectNode(const QString &key) {
  const int index = nodeIndex_.value(key, -1);
  setSelection(index, false);
  reveal(index);
}

void MapCanvas::setSelection(int index, bool notify) {
  const bool changed = selected_ != index;
  selected_ = index;
  const auto key = index < 0 ? QString() : scene_.nodes[index].key;
  QString description;
  if (index < 0) {
    description = tr("Use arrow keys to select a node, Enter to open it, "
                     "plus and minus to zoom, and Home to fit.");
  } else {
    const auto &node = scene_.nodes[index];
    description = tr("%1. %2. %3 incoming calls, %4 outgoing calls. "
                     "Use arrow keys to move or Enter to open.")
                      .arg(node.title, node.subtitle)
                      .arg(node.incoming)
                      .arg(node.outgoing);
  }
  if (description != accessibleDescription()) {
    setAccessibleDescription(description);
    QAccessibleEvent descriptionChanged(this, QAccessible::DescriptionChanged);
    QAccessible::updateAccessibility(&descriptionChanged);
  }
  if (changed) {
    update();
  }
  if (changed && notify && onSelect) {
    onSelect(key);
  }
}

void MapCanvas::setHover(int index) {
  if (hovered_ != index) {
    QToolTip::hideText();
    hovered_ = index;
    update();
  }
  if (!panning_) {
    setCursor(spaceHeld_ ? Qt::OpenHandCursor
                         : index >= 0 ? Qt::PointingHandCursor : Qt::OpenHandCursor);
  }
}

void MapCanvas::fit() {
  fitted_ = true;
  const auto &bounds = scene_.bounds;
  scale_ = 1.0;
  offset_ = {};
  if (!bounds.isEmpty()) {
    const double availableWidth = std::max(1, width() - 24);
    const double availableHeight = std::max(1, height() - 24);
    scale_ = std::min({1.15, availableWidth / bounds.width(), availableHeight / bounds.height()});
    offset_ = QPointF(width() / 2.0, height() / 2.0) - bounds.center() * scale_;
  }
  fitScale_ = scale_;
  update();
  if (onZoom) {
    onZoom(zoomPercent());
  }
}

void MapCanvas::zoomBy(double factor) {
  zoomAt(factor, QPointF(width() / 2.0, height() / 2.0));
}

void MapCanvas::zoomAt(double factor, QPointF anchor) {
  if (scene_.nodes.isEmpty() || !std::isfinite(factor) || factor <= 0) {
    return;
  }
  const auto newScale = std::clamp(scale_ * factor, std::min(minZoom, fitScale_), maxZoom);
  if (newScale == scale_) {
    return;
  }
  const auto anchorInScene = mapFromScreen(anchor);
  fitted_ = false;
  scale_ = newScale;
  offset_ = anchor - anchorInScene * scale_;
  update();
  if (onZoom) {
    onZoom(zoomPercent());
  }
}

void MapCanvas::reveal(int index) {
  if (index < 0) {
    return;
  }
  const auto &box = scene_.nodes[index].rect;
  const auto onScreen = QRectF(mapToScreen(box.topLeft()), mapToScreen(box.bottomRight()));
  if (!rect().adjusted(14, 14, -14, -14).contains(onScreen.toAlignedRect())) {
    offset_ = QPointF(width() / 2.0, height() / 2.0) - box.center() * scale_;
    fitted_ = false;
    update();
  }
}

void MapCanvas::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.fillRect(rect(), background);
  QRadialGradient wash(QPointF(width() * 0.43, height() * 0.32),
                       std::max(1, std::max(width(), height())) * 0.72);
  wash.setColorAt(0, QColor("#1B222C"));
  wash.setColorAt(1, background);
  painter.fillRect(rect(), wash);
  painter.setRenderHint(QPainter::Antialiasing);

  double spacing = 24.0 * scale_;
  while (spacing < 17) {
    spacing *= 2;
  }
  const int firstRow = int(std::floor(-offset_.y() / spacing));
  const int firstColumn = int(std::floor(-offset_.x() / spacing));
  QPolygonF minor, major;
  for (int row = firstRow; offset_.y() + row * spacing < height(); ++row) {
    for (int column = firstColumn; offset_.x() + column * spacing < width(); ++column) {
      const auto center = offset_ + QPointF(column * spacing, row * spacing);
      if (row % 4 == 0 && column % 4 == 0) {
        major.append(center);
      } else {
        minor.append(center);
      }
    }
  }
  painter.setPen(QPen(grid, 1.6, Qt::SolidLine, Qt::RoundCap));
  painter.drawPoints(minor);
  painter.setPen(QPen(majorGrid, 2.2, Qt::SolidLine, Qt::RoundCap));
  painter.drawPoints(major);

  const int active = hovered_ >= 0 ? hovered_ : selected_;
  QSet<int> neighbors;
  const auto viewport = QRectF(mapFromScreen(QPointF()), mapFromScreen(QPointF(width(), height())));
  painter.save();
  painter.translate(offset_);
  painter.scale(scale_, scale_);

  const auto edgeColor = [&](const EdgeVisual &edge, bool highlighted) {
    return highlighted ? (edge.from == active ? ochre : teal)
                       : translucent(edge.cycle ? cycleColor : QColor("#8194B2"),
                                     active < 0 ? 184 : 109);
  };
  const auto drawEdge = [&](const EdgeVisual &edge, bool highlighted) {
    const auto color = edgeColor(edge, highlighted);
    const auto weight = std::clamp(1.18 + 0.46 * std::log2(std::max(1, edge.count)), 1.18, 3.4);
    painter.setBrush(Qt::NoBrush);
    if (highlighted) {
      painter.setPen(QPen(translucent(color, 35), weight + 5.0, Qt::SolidLine, Qt::RoundCap));
      painter.drawPath(edge.path);
    }
    painter.setPen(QPen(color, std::max(weight + (highlighted ? 0.35 : 0.0), 0.85 / scale_),
                        Qt::SolidLine, Qt::RoundCap));
    painter.drawPath(edge.path);
    if (scale_ >= 0.24 || highlighted) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(color);
      painter.drawPolygon(edge.arrow);
    }
  };

  QVector<const EdgeVisual *> activeEdges;
  for (const auto &edge : edges_) {
    if (!edge.bounds.intersects(viewport)) {
      continue;
    }
    if (edge.from == active || edge.to == active) {
      neighbors.insert(edge.from == active ? edge.to : edge.from);
      activeEdges.append(&edge);
    } else {
      drawEdge(edge, false);
    }
  }
  for (const auto *edge : activeEdges) {
    drawEdge(*edge, true);
  }

  if (scale_ >= 0.53) {
    QVector<QRectF> labels;
    auto font = metadataFont_;
    font.setPixelSize(std::max(font.pixelSize(), qRound(9 / scale_)));
    const QFontMetricsF metrics(font);
    const auto labelHeight = metrics.height() + 4;
    painter.setFont(font);
    const auto drawCount = [&](const EdgeVisual &edge, bool highlighted) {
      const auto count = QString::number(edge.count);
      const auto labelWidth = metrics.horizontalAdvance(count) + 12;
      for (const double fraction : {0.54, 0.65, 0.39, 0.76, 0.25}) {
        const auto center = edge.path.pointAtPercent(fraction);
        const QRectF label(center.x() - labelWidth / 2, center.y() - labelHeight / 2,
                           labelWidth, labelHeight);
        const auto padded = label.adjusted(-3, -3, 3, 3);
        if (!viewport.contains(label) ||
            std::any_of(labels.cbegin(), labels.cend(),
                        [&](const QRectF &other) { return padded.intersects(other); }) ||
            std::any_of(scene_.nodes.cbegin(), scene_.nodes.cend(),
                        [&](const MapNode &node) { return padded.intersects(node.rect); })) {
          continue;
        }
        const auto color = edgeColor(edge, highlighted);
        labels.append(label);
        painter.setPen(QPen(translucent(color, highlighted ? 165 : 108), 1));
        painter.setBrush(background);
        painter.drawRoundedRect(label, 5, 5);
        painter.setPen(highlighted ? color : secondary);
        painter.drawText(label, Qt::AlignCenter, count);
        return;
      }
    };
    for (const auto *edge : activeEdges) {
      drawCount(*edge, true);
    }
    if (active < 0 && edges_.size() <= 32) {
      for (const auto &edge : edges_) {
        if (edge.bounds.intersects(viewport)) {
          drawCount(edge, false);
        }
      }
    }
  }

  constexpr double compactScale = 0.47;
  auto titleFont = titleFont_;
  titleFont.setPixelSize(std::max(titleFont.pixelSize(), qRound(12 / std::max(scale_, compactScale))));
  const QFontMetricsF titleMetrics(titleFont), metadataMetrics(metadataFont_);
  for (int i = 0; i < scene_.nodes.size(); ++i) {
    const auto &node = scene_.nodes[i];
    const auto &box = node.rect;
    if (!box.adjusted(-5, -5, 5, 7).intersects(viewport)) {
      continue;
    }
    const auto color = accent(node.kind);
    const bool selected = i == selected_;
    const bool hovered = i == hovered_;
    const bool near = neighbors.contains(i);
    const bool dim = active >= 0 && !selected && !hovered && !near;
    const double radius = 9.0;
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(6, 10, 16, 92));
    painter.drawRoundedRect(box.translated(0, 3), radius, radius);
    if (selected || hovered) {
      painter.setBrush(Qt::NoBrush);
      painter.setPen(QPen(translucent(selected ? ochre : color, 37), 4.0));
      painter.drawRoundedRect(box.adjusted(-2, -2, 2, 2), radius + 2, radius + 2);
    }

    QLinearGradient surface(box.topLeft(), box.bottomLeft());
    surface.setColorAt(0, selected ? QColor("#332B22") : QColor("#242C38"));
    surface.setColorAt(1, selected ? QColor("#211E1B") : QColor("#1B222C"));
    painter.setBrush(surface);
    const auto outline = selected ? ochre : translucent(color, hovered ? 208 : near ? 144 : dim ? 62 : 103);
    painter.setPen(QPen(outline, std::max(selected ? 1.5 : 1.0, 0.75 / scale_)));
    painter.drawRoundedRect(box, radius, radius);

    if (scale_ < compactScale) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(translucent(color, dim ? 146 : 224));
      painter.drawRoundedRect(QRectF(box.left() + 14, box.top() + 15, 16, box.height() - 30), 4, 4);
      continue;
    }

    drawGlyph(painter, QPointF(box.left() + 27, box.center().y()), node.kind,
              translucent(color, dim ? 155 : 255));
    const auto textLeft = box.left() + 50;
    const auto textWidth = box.width() - 65;
    const auto title = titleMetrics.elidedText(node.title, Qt::ElideMiddle, textWidth);
    painter.setFont(titleFont);
    painter.setPen(dim ? QColor("#B7C0CC") : light);
    if (scale_ >= 0.75 && !node.subtitle.isEmpty()) {
      painter.drawText(QRectF(textLeft, box.center().y() - 23, textWidth, 23),
                       Qt::AlignLeft | Qt::AlignVCenter, title);
      painter.setFont(metadataFont_);
      painter.setPen(dim ? QColor("#8996A8") : secondary);
      painter.drawText(QRectF(textLeft, box.center().y() + 2, textWidth, 18),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       metadataMetrics.elidedText(node.subtitle, Qt::ElideRight, textWidth));
    } else {
      painter.drawText(QRectF(textLeft, box.top(), textWidth, box.height()),
                       Qt::AlignLeft | Qt::AlignVCenter, title);
    }
  }
  painter.restore();

  // Keep the hovered or selected title readable when the graph is fitted very small.
  if (scale_ < compactScale && active >= 0 && width() > 48 && height() > 52) {
    const auto &node = scene_.nodes[active];
    const auto center = mapToScreen(node.rect.center());
    if (rect().contains(center.toPoint())) {
      auto font = titleFont_;
      font.setPixelSize(13);
      const QFontMetricsF metrics(font);
      const auto text = metrics.elidedText(node.title, Qt::ElideMiddle, std::min(280, width() - 36));
      const auto labelWidth = metrics.horizontalAdvance(text) + 20;
      constexpr double labelHeight = 25.0;
      const auto labelLeft = std::clamp(center.x() - labelWidth / 2, 8.0, width() - labelWidth - 8);
      const auto above = center.y() - node.rect.height() * scale_ / 2 - labelHeight - 7;
      const auto below = center.y() + node.rect.height() * scale_ / 2 + 7;
      const auto labelTop = above >= 8 ? above : std::min(below, height() - labelHeight - 8);
      const QRectF label(labelLeft, labelTop, labelWidth, labelHeight);
      painter.setFont(font);
      painter.setPen(QPen(active == selected_ ? ochre : accent(node.kind), 1));
      painter.setBrush(QColor("#202731"));
      painter.drawRoundedRect(label, 6, 6);
      painter.setPen(light);
      painter.drawText(label, Qt::AlignCenter, text);
    }
  }

  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(hasFocus() ? translucent(ochre, 143) : border, 1));
  painter.drawRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5));
}

void MapCanvas::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  if (fitted_) {
    fit();
  } else if (event->oldSize().isValid()) {
    const auto delta = event->size() - event->oldSize();
    offset_ += QPointF(delta.width(), delta.height()) / 2;
  }
}

void MapCanvas::mousePressEvent(QMouseEvent *event) {
  if (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton) {
    QWidget::mousePressEvent(event);
    return;
  }
  setFocus(Qt::MouseFocusReason);
  dragButton_ = event->button();
  pressPoint_ = event->position();
  pressOffset_ = offset_;
  pressed_ = nodeAt(pressPoint_);
  canPan_ = pressed_ < 0 || event->button() == Qt::MiddleButton || spaceHeld_;
  if (canPan_) {
    QToolTip::hideText();
    setCursor(Qt::ClosedHandCursor);
  }
  event->accept();
}

void MapCanvas::mouseMoveEvent(QMouseEvent *event) {
  const auto delta = event->position() - pressPoint_;
  if (dragButton_ != Qt::NoButton && canPan_ &&
      (panning_ || delta.manhattanLength() >= QApplication::startDragDistance())) {
    panning_ = true;
    spacePanned_ = spacePanned_ || spaceHeld_;
    fitted_ = false;
    offset_ = pressOffset_ + delta;
    setHover(-1);
    setCursor(Qt::ClosedHandCursor);
    update();
  } else if (dragButton_ == Qt::NoButton) {
    setHover(nodeAt(event->position()));
  }
  event->accept();
}

void MapCanvas::finishPan() {
  panning_ = false;
  canPan_ = false;
  dragButton_ = Qt::NoButton;
  setCursor(hovered_ >= 0 && !spaceHeld_ ? Qt::PointingHandCursor : Qt::OpenHandCursor);
}

void MapCanvas::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() != dragButton_) {
    QWidget::mouseReleaseEvent(event);
    return;
  }
  const int index = nodeAt(event->position());
  const bool select = !panning_ && !spaceHeld_ && event->button() == Qt::LeftButton && pressed_ == index &&
                      (event->position() - pressPoint_).manhattanLength() < QApplication::startDragDistance();
  finishPan();
  setHover(index);
  if (select) {
    setSelection(index, true);
  }
  event->accept();
}

void MapCanvas::mouseDoubleClickEvent(QMouseEvent *event) {
  const int index = nodeAt(event->position());
  if (event->button() == Qt::LeftButton && !spaceHeld_ && index >= 0) {
    const auto key = scene_.nodes[index].key;
    setSelection(index, true);
    if (onActivate) {
      onActivate(key);
    }
    event->accept();
  } else {
    mousePressEvent(event);
  }
}

void MapCanvas::wheelEvent(QWheelEvent *event) {
  const double steps = event->pixelDelta().y() != 0 ? event->pixelDelta().y() / 90.0
                                                    : event->angleDelta().y() / 120.0;
  if (steps == 0) {
    QWidget::wheelEvent(event);
    return;
  }
  zoomAt(std::pow(1.18, steps), event->position());
  setHover(nodeAt(event->position()));
  event->accept();
}

void MapCanvas::leaveEvent(QEvent *event) {
  setHover(-1);
  QWidget::leaveEvent(event);
}

bool MapCanvas::event(QEvent *event) {
  if (event->type() == QEvent::NativeGesture) {
    const auto *native = static_cast<QNativeGestureEvent *>(event);
    if (native->gestureType() == Qt::ZoomNativeGesture) {
      zoomAt(1 + native->value(), native->position());
      return true;
    }
  }
  if (event->type() == QEvent::ToolTip) {
    const auto *help = static_cast<QHelpEvent *>(event);
    const auto index = nodeAt(help->pos());
    if (!panning_ && index >= 0) {
      const auto &node = scene_.nodes[index];
      const auto text = node.tooltip.isEmpty() ? node.title : node.tooltip;
      QToolTip::showText(help->globalPos(), QStringLiteral("<p style='white-space:pre'>%1</p>")
                                                .arg(text.toHtmlEscaped()), this);
    } else {
      QToolTip::hideText();
    }
    return true;
  }
  if (event->type() == QEvent::Gesture) {
    auto *gestures = static_cast<QGestureEvent *>(event);
    if (auto *gesture = gestures->gesture(Qt::PinchGesture)) {
      auto *pinch = static_cast<QPinchGesture *>(gesture);
      if (pinch->changeFlags().testFlag(QPinchGesture::ScaleFactorChanged) &&
          pinch->lastScaleFactor() > 0) {
        zoomAt(pinch->scaleFactor() / pinch->lastScaleFactor(), pinch->centerPoint());
      }
      gestures->accept(pinch);
      return true;
    }
  }
  return QWidget::event(event);
}

int MapCanvas::navigationTarget(QPointF direction) const {
  const auto origin = selected_ >= 0 ? scene_.nodes[selected_].rect.center()
                                     : mapFromScreen(QPointF(width() / 2.0, height() / 2.0));
  int best = -1;
  double bestScore = std::numeric_limits<double>::infinity();
  for (int i = 0; i < scene_.nodes.size(); ++i) {
    if (i == selected_) {
      continue;
    }
    const auto delta = scene_.nodes[i].rect.center() - origin;
    const auto forward = QPointF::dotProduct(delta, direction);
    const auto cross = std::abs(delta.x() * direction.y() - delta.y() * direction.x());
    if (selected_ >= 0 && forward <= 0) {
      continue;
    }
    const auto score = selected_ < 0 ? std::hypot(delta.x(), delta.y())
                                    : std::hypot(forward, 2.2 * cross);
    if (score < bestScore) {
      bestScore = score;
      best = i;
    }
  }
  return best;
}

void MapCanvas::keyPressEvent(QKeyEvent *event) {
  QPointF direction;
  switch (event->key()) {
  case Qt::Key_Left:
    direction = {-1, 0};
    break;
  case Qt::Key_Right:
    direction = {1, 0};
    break;
  case Qt::Key_Up:
    direction = {0, -1};
    break;
  case Qt::Key_Down:
    direction = {0, 1};
    break;
  case Qt::Key_Space:
    if (!event->isAutoRepeat()) {
      spaceHeld_ = true;
      spacePanned_ = false;
      if (!panning_) {
        setCursor(Qt::OpenHandCursor);
      }
    }
    return;
  case Qt::Key_Return:
  case Qt::Key_Enter:
    if (selected_ >= 0 && onActivate && !event->isAutoRepeat()) {
      onActivate(scene_.nodes[selected_].key);
    }
    return;
  case Qt::Key_Plus:
  case Qt::Key_Equal:
    zoomBy(1.22);
    return;
  case Qt::Key_Minus:
    zoomBy(1.0 / 1.22);
    return;
  case Qt::Key_0:
  case Qt::Key_Home:
    fit();
    return;
  case Qt::Key_Escape:
    setSelection(-1, true);
    return;
  default:
    QWidget::keyPressEvent(event);
    return;
  }
  if (event->modifiers().testFlag(Qt::ShiftModifier)) {
    offset_ -= direction * 64;
    fitted_ = false;
    update();
    return;
  }
  const int next = navigationTarget(direction);
  if (next >= 0) {
    setHover(-1);
    reveal(next);
    setSelection(next, true);
  }
}

void MapCanvas::keyReleaseEvent(QKeyEvent *event) {
  if (event->key() != Qt::Key_Space) {
    QWidget::keyReleaseEvent(event);
    return;
  }
  if (event->isAutoRepeat()) {
    return;
  }
  if (spaceHeld_ && !spacePanned_ && dragButton_ == Qt::NoButton && selected_ >= 0 && onActivate) {
    onActivate(scene_.nodes[selected_].key);
  }
  spaceHeld_ = false;
  setHover(hovered_);
}

void MapCanvas::focusOutEvent(QFocusEvent *event) {
  spaceHeld_ = false;
  finishPan();
  QWidget::focusOutEvent(event);
  update();
}

} // namespace sq::gui
