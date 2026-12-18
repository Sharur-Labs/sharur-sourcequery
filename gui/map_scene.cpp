#include "map_scene.hpp"
#include "../native/graph_query.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace sq::gui {
namespace {

constexpr int nodeBudget = 120;
constexpr int edgeBudget = 300;
constexpr qreal cardWidth = 208;
constexpr qreal cardHeight = 76;
constexpr qreal gap = 54;
constexpr qreal pitchX = cardWidth + gap;
constexpr qreal pitchY = cardHeight + gap;
constexpr qreal margin = 32;

struct Candidate {
  MapKind kind;
  QString key, path;
  std::uint32_t id = 0;
  int files = 0, functions = 0;
  int priority = 0;
};

struct Projection {
  std::vector<Candidate> candidates;
  std::vector<int> functionNodes;
};

QString fileKey(std::uint32_t id) { return QStringLiteral("f:") + QString::number(id); }

QString functionKey(std::uint32_t id) { return QStringLiteral("n:") + QString::number(id); }

QString folderKey(const QString &path) { return QStringLiteral("d:") + path; }

QString parentPath(const QString &path) {
  const auto slash = path.lastIndexOf(QLatin1Char('/'));
  return slash < 0 ? QString() : path.left(slash);
}

QString baseName(const QString &path) {
  return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
}

std::uint32_t keyId(const QString &key, const QString &prefix, std::size_t size) {
  if (!key.startsWith(prefix))
    return 0;
  const auto id = key.mid(2).toUInt();
  return id <= size ? id : 0;
}

QString pathOf(const CodeGraph &graph, std::uint32_t id) {
  return QString::fromStdString(graph.files[id - 1].path);
}

bool validFile(const CodeGraph &graph, std::uint32_t id) {
  return id > 0 && id <= graph.files.size();
}

bool validFunction(const CodeGraph &graph, std::uint32_t id) {
  return id > 0 && id <= graph.functions.size() && validFile(graph, graph.functions[id - 1].file);
}

int add(Projection &projection, Candidate candidate) {
  const auto index = static_cast<int>(projection.candidates.size());
  projection.candidates.push_back(std::move(candidate));
  return index;
}

Projection overview(const CodeGraph &graph, const MapOptions &options) {
  Projection projection;
  projection.functionNodes.resize(graph.functions.size(), -1);
  std::vector<int> functionCounts(graph.files.size());
  for (const auto &function : graph.functions)
    if (validFile(graph, function.file))
      ++functionCounts[function.file - 1];

  auto expanded = options.expanded;
  auto revealFile = keyId(options.reveal, QStringLiteral("f:"), graph.files.size());
  const auto revealFunction = keyId(options.reveal, QStringLiteral("n:"), graph.functions.size());
  QString revealPath;
  if (validFunction(graph, revealFunction)) {
    revealFile = graph.functions[revealFunction - 1].file;
    expanded.insert(fileKey(revealFile));
  }
  if (revealFile)
    revealPath = pathOf(graph, revealFile);
  else if (options.reveal.startsWith(QStringLiteral("d:")))
    revealPath = options.reveal.mid(2);
  for (auto parent = parentPath(revealPath); !parent.isEmpty(); parent = parentPath(parent))
    expanded.insert(folderKey(parent));
  // An already expanded search result needs to become a card before it can be selected.
  expanded.remove(options.reveal);

  QHash<QString, int> folders;
  std::vector<int> fileNodes(graph.files.size(), -1);
  std::vector<QString> openFilePaths(graph.files.size());
  for (std::size_t i = 0; i < graph.files.size(); ++i) {
    const auto id = static_cast<std::uint32_t>(i + 1);
    const auto path = pathOf(graph, id);
    auto slash = path.indexOf(QLatin1Char('/'));
    int depth = 0;
    int index = -1;
    while (slash > 0) {
      const auto directory = path.left(slash);
      const auto key = folderKey(directory);
      if (!expanded.contains(key)) {
        const auto existing = folders.constFind(key);
        if (existing == folders.cend()) {
          index = add(projection, {MapKind::folder, key, directory, 0, 0, 0,
                                   key == options.reveal ? -1 : depth ? 0 : 1});
          folders.insert(key, index);
        } else {
          index = existing.value();
        }
        auto &folder = projection.candidates[index];
        ++folder.files;
        folder.functions += functionCounts[i];
        break;
      }
      ++depth;
      slash = path.indexOf(QLatin1Char('/'), slash + 1);
    }
    if (index < 0) {
      const auto key = fileKey(id);
      if (functionCounts[i] && expanded.contains(key)) {
        openFilePaths[i] = path;
      } else {
        index = add(projection, {MapKind::file, key, path, id, 1, functionCounts[i],
                                 key == options.reveal ? -1 : depth ? 0 : 1});
      }
    }
    fileNodes[i] = index;
  }
  for (std::size_t i = 0; i < graph.functions.size(); ++i) {
    const auto file = graph.functions[i].file;
    if (!validFile(graph, file))
      continue;
    int index = fileNodes[file - 1];
    if (index < 0) {
      const auto id = static_cast<std::uint32_t>(i + 1);
      const auto key = functionKey(id);
      index = add(projection, {MapKind::function, key, openFilePaths[file - 1], id, 0, 0,
                               key == options.reveal ? -1 : 0});
    }
    projection.functionNodes[i] = index;
  }
  return projection;
}

Projection neighborhood(const CodeGraph &graph, const MapOptions &options, std::uint32_t focus) {
  const auto distances = graph_distances(graph, focus, std::max(options.hops, 0));
  Projection projection;
  projection.functionNodes.resize(graph.functions.size(), -1);
  auto include = [&](std::uint32_t id, int priority) {
    const auto file = graph.functions[id - 1].file;
    projection.functionNodes[id - 1] =
        add(projection, {MapKind::function, functionKey(id), pathOf(graph, file), id, 0, 0, priority});
  };
  for (std::size_t i = 0; i < distances.size(); ++i) {
    if (distances[i] != graph_unreachable && validFunction(graph, i + 1))
      include(i + 1, i + 1 == focus ? -2 : static_cast<int>(distances[i]));
  }

  const auto reveal = keyId(options.reveal, QStringLiteral("n:"), graph.functions.size());
  if (validFunction(graph, reveal) && reveal != focus) {
    const auto index = projection.functionNodes[reveal - 1];
    if (index < 0)
      include(reveal, -1);
    else
      projection.candidates[index].priority = -1;
  } else if (!reveal && !options.reveal.isEmpty()) {
    auto revealed = overview(graph, options);
    for (auto &candidate : revealed.candidates) {
      if (candidate.key == options.reveal) {
        add(projection, std::move(candidate));
        break;
      }
    }
  }
  return projection;
}

QString filesLabel(int count) {
  return QString::number(count) + (count == 1 ? QStringLiteral(" file") : QStringLiteral(" files"));
}

QString functionsLabel(int count) {
  return QString::number(count) +
         (count == 1 ? QStringLiteral(" function") : QStringLiteral(" functions"));
}

MapNode makeNode(const CodeGraph &graph, const Candidate &candidate) {
  MapNode node{};
  node.kind = candidate.kind;
  node.key = candidate.key;
  node.title = baseName(candidate.path);
  node.tooltip = candidate.path;
  switch (candidate.kind) {
  case MapKind::folder:
    node.subtitle = filesLabel(candidate.files) + QStringLiteral(" · ") +
                    functionsLabel(candidate.functions);
    break;
  case MapKind::file: {
    const auto &file = graph.files[candidate.id - 1];
    const auto language = QString::fromStdString(file.language);
    node.subtitle = language.isEmpty() ? functionsLabel(candidate.functions) :
                    language + QStringLiteral(" · ") + functionsLabel(candidate.functions);
    if (file.has_errors)
      node.tooltip += QStringLiteral("\nContains parse errors");
    break;
  }
  case MapKind::function: {
    const auto &function = graph.functions[candidate.id - 1];
    node.title = QString::fromStdString(function.name);
    node.subtitle = baseName(candidate.path) + QStringLiteral(":%1").arg(function.line);
    node.tooltip += QStringLiteral(":%1:%2").arg(function.line).arg(function.column);
    break;
  }
  }
  if (node.kind != MapKind::function)
    node.tooltip += QLatin1Char('\n') + node.subtitle;
  return node;
}

struct Link {
  int from, to, weight;
};

struct Component {
  std::vector<int> nodes;
  std::vector<Link> links;
  QRectF bounds;
};

std::vector<Component> collectComponents(const MapScene &scene, const std::vector<QString> &groups,
                                         const std::vector<int> &degree) {
  std::vector<std::vector<int>> adjacency(scene.nodes.size());
  for (const auto &edge : scene.edges) {
    if (edge.from != edge.to) {
      adjacency[edge.from].push_back(edge.to);
      adjacency[edge.to].push_back(edge.from);
    }
  }
  std::vector<int> order(scene.nodes.size());
  std::iota(order.begin(), order.end(), 0);
  std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return degree[a] > degree[b]; });
  std::vector<Component> components;
  std::vector<int> componentOf(scene.nodes.size(), -1), localIndex(scene.nodes.size());
  QHash<QString, int> isolated;
  for (const auto start : order) {
    if (componentOf[start] >= 0)
      continue;
    int index = static_cast<int>(components.size());
    if (adjacency[start].empty()) {
      const auto previous = isolated.constFind(groups[start]);
      if (previous == isolated.cend()) {
        isolated.insert(groups[start], index);
        components.emplace_back();
      } else {
        index = previous.value();
      }
      componentOf[start] = index;
      components[index].nodes.push_back(start);
      continue;
    }
    components.emplace_back();
    auto &nodes = components.back().nodes;
    nodes.push_back(start);
    componentOf[start] = index;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
      localIndex[nodes[i]] = static_cast<int>(i);
      for (const int next : adjacency[nodes[i]]) {
        if (componentOf[next] < 0) {
          componentOf[next] = index;
          nodes.push_back(next);
        }
      }
    }
  }
  for (const auto &edge : scene.edges) {
    if (edge.from != edge.to)
      components[componentOf[edge.from]].links.push_back(
          {localIndex[edge.from], localIndex[edge.to], edge.count});
  }
  return components;
}

std::vector<QPointF> initialPositions(std::size_t count) {
  std::vector<QPointF> positions(count);
  // Spread deeper breadth-first layers around their neighborhood instead of putting leaves in
  // a tall rank. A fixed spiral also keeps the output independent of Qt's hash seed.
  for (std::size_t i = 1; i < count; ++i) {
    const qreal angle = i * 2.399963229728653;
    const qreal radius = std::sqrt(static_cast<qreal>(i));
    positions[i] = {radius * std::cos(angle), radius * std::sin(angle)};
  }
  return positions;
}

void relax(std::vector<QPointF> &positions, const std::vector<Link> &links) {
  std::vector<QPointF> forces(positions.size());
  for (int iteration = 0; iteration < 100; ++iteration) {
    for (std::size_t i = 0; i < positions.size(); ++i)
      forces[i] = -positions[i] * 0.06;
    for (std::size_t i = 0; i < positions.size(); ++i) {
      for (std::size_t j = i + 1; j < positions.size(); ++j) {
        const auto delta = positions[i] - positions[j];
        const qreal square = delta.x() * delta.x() + delta.y() * delta.y();
        const auto force = delta * (0.7 / std::max<qreal>(0.02, square * std::sqrt(square)));
        forces[i] += force;
        forces[j] -= force;
      }
    }
    for (const auto &link : links) {
      const auto delta = positions[link.to] - positions[link.from];
      const qreal distance = std::max<qreal>(0.04, std::hypot(delta.x(), delta.y()));
      const qreal weight = 0.19 + 0.06 * std::log2(1.0 + link.weight);
      auto force = delta * (weight * (distance - 1.33) / distance);
      force.rx() += 0.22 * (delta.x() - 1.18);
      forces[link.from] += force;
      forces[link.to] -= force;
    }
    const qreal step = 0.16 - 0.0013 * iteration;
    for (std::size_t i = 0; i < positions.size(); ++i) {
      const auto &force = forces[i];
      positions[i] += step * force / std::max<qreal>(1.0, std::hypot(force.x(), force.y()));
    }
  }
}

QRectF placeCard(const QPointF &center, const std::vector<QRectF> &placed, const QRectF &bounds) {
  auto inflated = [](const QPointF &position) {
    return QRectF(position.x() - pitchX / 2, position.y() - pitchY / 2, pitchX, pitchY);
  };
  auto open = [&](const QRectF &candidate) {
    return std::none_of(placed.cbegin(), placed.cend(),
                        [&](const QRectF &rect) { return rect.intersects(candidate); });
  };
  auto candidate = inflated(center);
  if (open(candidate))
    return candidate;
  for (int ring = 1; ring <= 24; ++ring) {
    // Look for the nearest available card slot around the relaxed position.
    const int samples = 8 * ring;
    for (int i = 0; i < samples; ++i) {
      const qreal angle = i * 6.283185307179586 / samples;
      candidate = inflated(center + QPointF(std::cos(angle) * pitchX * ring / 4,
                                            std::sin(angle) * pitchY * ring / 4));
      if (open(candidate))
        return candidate;
    }
  }
  return inflated({bounds.right() + pitchX / 2, center.y()});
}

void arrangeComponent(Component &component, MapScene &scene) {
  std::vector<QPointF> positions;
  if (component.links.empty()) {
    const int columns = static_cast<int>(std::ceil(std::sqrt(0.72 * component.nodes.size())));
    for (std::size_t i = 0; i < component.nodes.size(); ++i) {
      const auto row = i / columns;
      positions.push_back({static_cast<qreal>(i % columns) + (row % 2) * 0.18,
                           static_cast<qreal>(row)});
    }
  } else {
    positions = initialPositions(component.nodes.size());
    relax(positions, component.links);
  }
  std::vector<QRectF> placed;
  QRectF occupied;
  for (const auto &position : positions) {
    const auto rect = placeCard({position.x() * pitchX, position.y() * pitchY}, placed, occupied);
    occupied = occupied.united(rect);
    placed.push_back(rect);
  }
  const auto offset = -occupied.topLeft() - QPointF(gap / 2, gap / 2);
  for (std::size_t i = 0; i < placed.size(); ++i) {
    scene.nodes[component.nodes[i]].rect =
        placed[i].adjusted(gap / 2, gap / 2, -gap / 2, -gap / 2).translated(offset);
  }
  component.bounds = QRectF(0, 0, occupied.width() - gap, occupied.height() - gap);
}

void layout(MapScene &scene, const std::vector<QString> &groups) {
  if (scene.nodes.isEmpty())
    return;
  std::vector<int> degree(scene.nodes.size());
  for (const auto &edge : scene.edges) {
    if (edge.from != edge.to) {
      ++degree[edge.from];
      ++degree[edge.to];
    }
  }
  auto components = collectComponents(scene, groups, degree);
  std::stable_sort(components.begin(), components.end(), [](const auto &a, const auto &b) {
    return a.nodes.size() > b.nodes.size();
  });
  qreal area = 0, widest = 0;
  for (auto &component : components) {
    arrangeComponent(component, scene);
    area += (component.bounds.width() + gap) * (component.bounds.height() + gap);
    widest = std::max(widest, component.bounds.width());
  }
  // Include the first disconnected component alongside the main cluster when
  // it fits in the desktop aspect ratio. Stacking these can halve label size.
  const qreal shelfWidth = std::max({widest, std::sqrt(area * 1.6),
                                     components.front().bounds.height() * 2.35});
  qreal x = 0, y = 0, shelfHeight = 0, width = 0;
  for (const auto &component : components) {
    if (x > 0 && x + component.bounds.width() > shelfWidth) {
      x = 0;
      y += shelfHeight + gap;
      shelfHeight = 0;
    }
    for (const auto index : component.nodes)
      scene.nodes[index].rect.translate(x + margin, y + margin);
    width = std::max(width, x + component.bounds.width());
    shelfHeight = std::max(shelfHeight, component.bounds.height());
    x += component.bounds.width() + gap;
  }
  scene.bounds = QRectF(0, 0, width + 2 * margin, y + shelfHeight + 2 * margin);
}

void limitEdges(MapScene &scene, const MapOptions &options) {
  if (scene.edges.size() <= edgeBudget)
    return;
  const auto priority = [&](const MapEdge &edge) {
    const auto &from = scene.nodes[edge.from].key;
    const auto &to = scene.nodes[edge.to].key;
    if (from == options.focus || to == options.focus)
      return 0;
    if (from == options.reveal || to == options.reveal)
      return 1;
    return 2;
  };
  std::stable_sort(scene.edges.begin(), scene.edges.end(), [&](const auto &a, const auto &b) {
    const int pa = priority(a), pb = priority(b);
    return pa == pb ? a.count > b.count : pa < pb;
  });

  // Preserve a spanning forest before trimming links so that the cap cannot detach a card.
  std::vector<int> parents(scene.nodes.size());
  std::iota(parents.begin(), parents.end(), 0);
  auto root = [&](int index) {
    while (parents[index] != index) {
      parents[index] = parents[parents[index]];
      index = parents[index];
    }
    return index;
  };
  QVector<MapEdge> retained;
  retained.reserve(edgeBudget);
  std::vector<bool> inForest(scene.edges.size());
  for (qsizetype i = 0; i < scene.edges.size(); ++i) {
    const auto &edge = scene.edges[i];
    const int from = root(edge.from), to = root(edge.to);
    if (from != to) {
      parents[to] = from;
      inForest[i] = true;
      retained.push_back(edge);
    }
  }
  for (qsizetype i = 0; i < scene.edges.size() && retained.size() < edgeBudget; ++i)
    if (!inForest[i])
      retained.push_back(scene.edges[i]);
  scene.hidden += scene.edges.size() - retained.size();
  scene.edges = std::move(retained);
}

} // namespace

MapScene projectMap(const CodeGraph &graph, const MapOptions &options) {
  MapScene scene;
  const auto focus = keyId(options.focus, QStringLiteral("n:"), graph.functions.size());
  const bool focused = validFunction(graph, focus);
  auto projection = focused ? neighborhood(graph, options, focus) : overview(graph, options);
  std::vector<int> order(projection.candidates.size());
  std::iota(order.begin(), order.end(), 0);
  const auto count = std::min(order.size(), static_cast<std::size_t>(nodeBudget));
  std::partial_sort(order.begin(), order.begin() + count, order.end(), [&](int a, int b) {
    const auto &left = projection.candidates[a], &right = projection.candidates[b];
    if (left.priority != right.priority)
      return left.priority < right.priority;
    if (left.path != right.path)
      return left.path < right.path;
    return a < b;
  });
  scene.hidden = static_cast<int>(order.size() - count);
  std::vector<int> visible(projection.candidates.size(), -1);
  std::vector<QString> groups;
  for (std::size_t i = 0; i < count; ++i) {
    const int index = order[i];
    const auto &candidate = projection.candidates[index];
    visible[index] = scene.nodes.size();
    scene.nodes.push_back(makeNode(graph, candidate));
    groups.push_back(candidate.kind == MapKind::function ? candidate.path : parentPath(candidate.path));
  }
  auto candidateOf = [&](std::uint32_t id) {
    return id > 0 && id <= graph.functions.size() ? projection.functionNodes[id - 1] : -1;
  };
  std::vector<int> callCounts(count * count);
  for (const auto &call : graph.calls) {
    const int from = candidateOf(call.from);
    if (from < 0)
      continue;
    if (!validFunction(graph, call.to)) {
      ++scene.unresolved;
      continue;
    }
    const int to = candidateOf(call.to);
    if (to < 0)
      continue;
    const int source = visible[from], target = visible[to];
    if (source >= 0)
      ++scene.nodes[source].outgoing;
    if (target >= 0)
      ++scene.nodes[target].incoming;
    if (source >= 0 && target >= 0)
      ++callCounts[source * count + target];
  }
  for (std::size_t from = 0; from < count; ++from) {
    for (std::size_t to = 0; to < count; ++to) {
      if (const int calls = callCounts[from * count + to])
        scene.edges.push_back({static_cast<int>(from), static_cast<int>(to), calls});
    }
  }
  limitEdges(scene, options);
  for (auto &node : scene.nodes)
    node.tooltip += QStringLiteral("\n%1 incoming · %2 outgoing").arg(node.incoming).arg(node.outgoing);
  layout(scene, groups);
  return scene;
}

} // namespace sq::gui
