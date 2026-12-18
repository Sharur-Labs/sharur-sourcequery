#pragma once

#include "../native/graph.hpp"

#include <QHash>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>

namespace sq::gui {
enum class MapKind { folder, file, function };
struct MapNode {
  QString key; // "d:" + relative dir, "f:" + file ID, "n:" + function ID
  MapKind kind;
  QString title, subtitle, tooltip;
  QRectF rect;
  int incoming = 0, outgoing = 0;
};
struct MapEdge {
  int from, to; // node indices
  int count;    // resolved call sites, aggregated
};
struct MapScene {
  QVector<MapNode> nodes;
  QVector<MapEdge> edges;
  QRectF bounds;
  int unresolved = 0;
  int hidden = 0; // explicitly indicate items beyond rendering budget
};
struct MapOptions {
  QSet<QString> expanded; // replace these clusters with their children
  QString focus; // n:ID for multi-hop focus, otherwise empty
  int hops = 2;
  QString reveal; // always include this key and open ancestors
};
MapScene projectMap(const CodeGraph &graph, const MapOptions &options);
} // namespace sq::gui
