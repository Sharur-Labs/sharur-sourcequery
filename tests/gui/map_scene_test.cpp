#include "../../gui/map_scene.hpp"

#include <cmath>
#include <stdexcept>
#include <string>

namespace {

using sq::CodeGraph;
using sq::gui::MapOptions;
using sq::gui::MapScene;
using sq::gui::projectMap;

void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

int findNode(const MapScene &scene, const char *key) {
  for (int i = 0; i < scene.nodes.size(); ++i)
    if (scene.nodes[i].key == QLatin1String(key))
      return i;
  return -1;
}

int calls(const MapScene &scene, const char *from, const char *to) {
  const auto source = findNode(scene, from);
  const auto target = findNode(scene, to);
  for (const auto &edge : scene.edges)
    if (edge.from == source && edge.to == target)
      return edge.count;
  return 0;
}

void checkLayout(const MapScene &scene) {
  for (int i = 0; i < scene.nodes.size(); ++i) {
    const auto &card = scene.nodes[i].rect;
    require(std::abs(card.width() - 208) < 0.01 && std::abs(card.height() - 76) < 0.01,
            "Map cards have the expected dimensions.");
    require(scene.bounds.contains(card), "The scene bounds contain every map card.");
    for (int j = 0; j < i; ++j)
      require(!card.adjusted(-26, -26, 26, 26).intersects(scene.nodes[j].rect.adjusted(-26, -26, 26, 26)),
              "Map cards leave room for arrowheads and call counts.");
  }
}

CodeGraph example() {
  return {
      {{"core/main.cpp", "cpp"}, {"core/deep/worker.cpp", "cpp"}, {"services/api.cpp", "cpp"},
       {"tests/fixture.cpp", "cpp"}, {"README.md", ""}, {"docs/guide.md", ""}},
      {{1, "start", 3, 1}, {1, "helper", 8, 1}, {2, "worker", 4, 1}, {3, "call_api", 4, 1},
       {4, "fixture", 4, 1}, {2, "monitor", 12, 1}, {4, "far", 5, 1}},
      {{1, 2, "helper", "resolved", 4, 3},
       {1, 3, "worker", "resolved", 5, 3},
       {1, 3, "worker", "resolved", 6, 3},
       {1, 1, "start", "resolved", 7, 3},
       {2, 4, "call_api", "resolved", 9, 3},
       {3, 1, "start", "resolved", 5, 3},
       {4, 5, "fixture", "resolved", 5, 3},
       {7, 5, "fixture", "resolved", 6, 3},
       {6, 1, "start", "resolved", 13, 3},
       {1, 0, "missing", "unresolved", 7, 9},
       {4, 0, "unknown", "ambiguous", 7, 9}},
  };
}

void checkOverview(const CodeGraph &graph) {
  const auto scene = projectMap(graph, {});
  require(scene.nodes.size() == 5 && findNode(scene, "f:5") >= 0 && findNode(scene, "d:docs") >= 0,
          "The overview includes unrelated folders and root files without definitions.");
  require(calls(scene, "d:core", "d:core") == 6 &&
              calls(scene, "d:core", "d:services") == 1 && calls(scene, "d:services", "d:core") == 0,
          "Folder links aggregate the sites in their original direction, including internal calls.");
  const auto core = scene.nodes[findNode(scene, "d:core")];
  require(core.incoming == 6 && core.outgoing == 7,
          "Node totals count each resolved call site, with loops counted in both directions.");
  require(scene.unresolved == 2 && scene.hidden == 0, "The overview reports unresolved calls separately.");
  checkLayout(scene);
  const auto repeat = projectMap(graph, {});
  for (int i = 0; i < scene.nodes.size(); ++i)
    require(repeat.nodes[i].key == scene.nodes[i].key && repeat.nodes[i].rect == scene.nodes[i].rect,
            "The same graph produces the same positions and node order.");
}

void checkExpansion(const CodeGraph &graph) {
  MapOptions options;
  options.expanded.insert(QStringLiteral("d:core"));
  auto scene = projectMap(graph, options);
  require(findNode(scene, "d:core") < 0 && findNode(scene, "d:core/deep") >= 0 &&
              findNode(scene, "f:1") >= 0 && findNode(scene, "f:2") < 0,
          "An expanded folder exposes only its direct children.");
  require(calls(scene, "f:1", "d:core/deep") == 2 && calls(scene, "d:core/deep", "f:1") == 2,
          "Aggregation preserves opposite directions between clusters.");
  options.expanded.insert(QStringLiteral("f:1"));
  scene = projectMap(graph, options);
  require(findNode(scene, "f:1") < 0 && calls(scene, "n:1", "n:2") == 1 &&
              calls(scene, "n:1", "n:1") == 1,
          "An expanded file exposes functions and their actual recursive calls.");
  options.reveal = QStringLiteral("n:3");
  scene = projectMap(graph, options);
  require(findNode(scene, "n:3") >= 0 && findNode(scene, "n:6") >= 0 &&
              findNode(scene, "d:core/deep") < 0 && findNode(scene, "f:2") < 0,
          "Revealing a function opens every ancestor and exposes its siblings.");
  options.reveal = QStringLiteral("f:1");
  scene = projectMap(graph, options);
  require(findNode(scene, "f:1") >= 0 && findNode(scene, "n:1") < 0,
          "An already expanded file remains selectable when it is the search result.");
  checkLayout(scene);
}

void checkFocus(const CodeGraph &graph) {
  MapOptions options;
  options.focus = QStringLiteral("n:1");
  options.hops = 1;
  auto scene = projectMap(graph, options);
  require(scene.nodes.size() == 4 && findNode(scene, "n:6") >= 0 && findNode(scene, "n:2") >= 0 &&
              findNode(scene, "n:4") < 0 && scene.unresolved == 1,
          "One hop includes both incoming and outgoing neighbors.");
  options.hops = 2;
  scene = projectMap(graph, options);
  require(scene.nodes.size() == 5 && calls(scene, "n:2", "n:4") == 1 &&
              calls(scene, "n:1", "n:3") == 2 && scene.unresolved == 2,
          "Two hops preserve call multiplicities and exclude unrelated nodes.");
  options.hops = 999;
  require(projectMap(graph, options).nodes.size() == 7, "Cycles terminate without duplicate nodes.");
  options.hops = 0;
  options.reveal = QStringLiteral("n:7");
  scene = projectMap(graph, options);
  require(scene.nodes.size() == 2 && findNode(scene, "n:7") >= 0,
          "A search result can be revealed outside a focused neighborhood.");
  checkLayout(scene);
}

void checkLargeRepository() {
  CodeGraph graph;
  graph.files.reserve(100000);
  for (int i = 0; i < 99999; ++i)
    graph.files.push_back({"entry_" + std::to_string(i) + ".cpp", "cpp"});
  graph.files.push_back({"zzzz.cpp", "cpp"});
  MapOptions options;
  options.reveal = QStringLiteral("f:100000");
  const auto scene = projectMap(graph, options);
  require(scene.nodes.size() < 200 && scene.hidden + scene.nodes.size() == 100000,
          "A large repository remains bounded and reports omitted cards.");
  require(findNode(scene, "f:100000") >= 0, "A reveal bypasses the usual node ordering and budget.");
  checkLayout(scene);
}

void checkDenseNeighborhood() {
  CodeGraph graph;
  graph.files.push_back({"main.cpp", "cpp"});
  for (int i = 1; i <= 35; ++i)
    graph.functions.push_back({1, "function_" + std::to_string(i), i, 1});
  graph.calls.push_back({1, 2, "first_link", "resolved", 1, 1});
  for (std::uint32_t from = 2; from <= 35; ++from)
    for (std::uint32_t to = 2; to <= 35; ++to)
      for (int site = 0; site < 3; ++site)
        graph.calls.push_back({from, to, "dense_link", "resolved", site + 1, 1});
  MapOptions options;
  options.focus = QStringLiteral("n:1");
  const auto scene = projectMap(graph, options);
  require(scene.nodes.size() == 35 && scene.edges.size() < 500 &&
              scene.hidden + scene.edges.size() == 34 * 34 + 1,
          "A dense scene reports links omitted by the edge budget.");
  require(calls(scene, "n:1", "n:2") == 1, "The edge budget preserves links to the focus.");
  checkLayout(scene);
}

} // namespace

int main() {
  const auto graph = example();
  checkOverview(graph);
  checkExpansion(graph);
  checkFocus(graph);
  checkLargeRepository();
  checkDenseNeighborhood();
  return 0;
}
