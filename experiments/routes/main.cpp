#include "cli.hpp"
#include "flow.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>

namespace {
using Id = std::size_t;
constexpr Id absent = std::numeric_limits<Id>::max();
constexpr std::size_t max_depth = 32;
constexpr std::size_t max_expansions = 5'000;
constexpr std::size_t max_edges = 50'000;
constexpr std::size_t max_uncertainty_examples = 8;

struct Anchor {
  std::string_view path;
  int line;
  int column;
};

int coordinate(std::string_view value) {
  int number = 0;
  const auto *end = value.data() + value.size();
  const auto parsed = std::from_chars(value.data(), end, number);
  if (parsed.ec != std::errc{} || parsed.ptr != end || number <= 0) {
    throw std::invalid_argument(
        "Definition anchors use PATH:LINE:COLUMN with positive coordinates.");
  }
  return number;
}

Anchor anchor(std::string_view value) {
  const auto last = value.rfind(':');
  const auto second = last == 0 || last == std::string_view::npos ? std::string_view::npos
                                                                  : value.rfind(':', last - 1);
  if (second == 0 || second == std::string_view::npos) {
    throw std::invalid_argument(
        "Definition anchors use PATH:LINE:COLUMN with positive coordinates.");
  }
  return {value.substr(0, second), coordinate(value.substr(second + 1, last - second - 1)),
          coordinate(value.substr(last + 1))};
}

struct Edge {
  Id target;
  const sq::Call *call;
  const sq::Argument *example;
  std::size_t linked_arguments;
};

struct UncertainCall {
  const sq::Call *call;
  std::string reason;
};

struct Definition {
  const sq::SourceFile *file;
  const sq::Function *function;
  std::vector<Edge> edges;
  std::vector<UncertainCall> uncertain;
};

using Graph = std::vector<Definition>;

std::string uncertainty_reason(const std::set<std::string_view> &statuses) {
  std::string reason = "no positive argument link";
  if (!statuses.empty()) {
    reason += " (";
    for (const auto status : statuses) {
      if (status != *statuses.begin()) {
        reason += ", ";
      }
      reason += status;
    }
    reason += ')';
  }
  return reason;
}

Graph build_graph(const std::vector<sq::SourceFile> &files) {
  Graph graph;
  std::unordered_map<const sq::Parameter *, Id> owners;
  for (const auto &file : files) {
    for (const auto &function : file.functions) {
      for (const auto &parameter : function.parameters) {
        owners.emplace(&parameter, graph.size());
      }
      graph.push_back({&file, &function, {}, {}});
    }
  }

  const auto links = sq::links(files);
  std::unordered_map<const sq::Argument *, const sq::Link *> by_argument;
  by_argument.reserve(links.size());
  for (const auto &link : links) {
    by_argument.emplace(link.argument, &link);
  }
  for (auto &definition : graph) {
    for (const auto &call : definition.function->calls) {
      if (call.arguments.empty()) {
        definition.uncertain.push_back({&call, "no indexed arguments"});
        continue;
      }
      Id target = absent;
      const sq::Argument *example = nullptr;
      std::size_t count = 0;
      bool conflicting = false;
      std::set<std::string_view> statuses;
      for (const auto &argument : call.arguments) {
        const auto record = by_argument.find(&argument);
        if (record == by_argument.end()) {
          statuses.insert("unlinked");
        } else if (record->second->target == nullptr || record->second->status != "resolved") {
          statuses.insert(record->second->status);
        } else {
          const auto candidate = owners.at(record->second->target);
          if (target != absent && candidate != target) {
            conflicting = true;
            break;
          }
          target = candidate;
          if (example == nullptr || argument.position < example->position) {
            example = &argument;
          }
          ++count;
        }
      }
      if (conflicting) {
        definition.uncertain.push_back({&call, "linked arguments name different definitions"});
      } else if (target == absent) {
        definition.uncertain.push_back({&call, uncertainty_reason(statuses)});
      } else {
        definition.edges.push_back({target, &call, example, count});
      }
    }
    const auto by_site = [](const auto &left, const auto &right) {
      return std::tie(left.call->line, left.call->column) <
             std::tie(right.call->line, right.call->column);
    };
    std::stable_sort(definition.edges.begin(), definition.edges.end(), by_site);
    std::stable_sort(definition.uncertain.begin(), definition.uncertain.end(), by_site);
  }
  return graph;
}

Id locate(const Graph &graph, const Anchor &where) {
  Id match = absent;
  for (Id id = 0; id < graph.size(); ++id) {
    const auto &definition = graph[id];
    if (definition.file->path == where.path && definition.function->line == where.line &&
        definition.function->column == where.column) {
      if (match != absent) {
        throw std::invalid_argument("More than one definition has that anchor.");
      }
      match = id;
    }
  }
  if (match == absent) {
    throw std::invalid_argument("No indexed definition at " + std::string(where.path) + ':' +
                                std::to_string(where.line) + ':' + std::to_string(where.column));
  }
  return match;
}

struct Visit {
  Id previous = absent;
  const Edge *edge = nullptr;
  std::size_t depth = 0;
};

enum class Stop { found, exhausted, bounded };

struct Search {
  Stop stop = Stop::exhausted;
  std::vector<const Edge *> route;
  std::vector<Id> expanded;
};

Search shortest(const Graph &graph, Id origin, Id destination, Id excluded = absent) {
  Search result;
  if (origin == destination) {
    result.stop = Stop::found;
    return result;
  }
  std::vector<Visit> visits(graph.size());
  std::vector<Id> queue{origin};
  visits[origin].previous = origin;
  std::size_t edges = 0;
  for (std::size_t head = 0; head < queue.size(); ++head) {
    if (head == max_expansions) {
      result.stop = Stop::bounded;
      return result;
    }
    const auto current = queue[head];
    result.expanded.push_back(current);
    for (const auto &edge : graph[current].edges) {
      if (edges++ == max_edges) {
        result.stop = Stop::bounded;
        return result;
      }
      if (edge.target == excluded || visits[edge.target].previous != absent) {
        continue;
      }
      if (visits[current].depth == max_depth) {
        result.stop = Stop::bounded;
        continue;
      }
      visits[edge.target] = {current, &edge, visits[current].depth + 1};
      if (edge.target == destination) {
        result.stop = Stop::found;
        for (Id step = destination; step != origin; step = visits[step].previous) {
          result.route.push_back(visits[step].edge);
        }
        std::reverse(result.route.begin(), result.route.end());
        return result;
      }
      queue.push_back(edge.target);
    }
  }
  return result;
}

void location(std::string_view path, int line, int column) {
  std::cout << sq::detail::display_text(path, std::numeric_limits<std::size_t>::max()) << ':'
            << line << ':' << column;
}

void definition(const Definition &item) {
  std::cout << sq::detail::display_text(item.function->name) << "  ";
  location(item.file->path, item.function->line, item.function->column);
}

void print_search(const Graph &graph, Id origin, const Search &result) {
  switch (result.stop) {
  case Stop::found: {
    const auto hops = result.route.size();
    std::cout << hops << (hops == 1 ? " hop" : " hops") << "\n  ";
    definition(graph[origin]);
    std::cout << '\n';
    auto caller = origin;
    for (const auto *edge : result.route) {
      std::cout << "  ";
      location(graph[caller].file->path, edge->call->line, edge->call->column);
      std::cout << "  " << sq::detail::display_text(edge->call->callee) << " -> ";
      definition(graph[edge->target]);
      std::cout << "  [argument " << edge->example->position << " = "
                << sq::detail::display_text(edge->example->text) << ", " << edge->linked_arguments
                << " linked]\n";
      caller = edge->target;
    }
    break;
  }
  case Stop::exhausted:
    std::cout << "No route in the modeled graph.\n";
    break;
  case Stop::bounded:
    std::cout << "Search limit reached before finding a route.\n";
    break;
  }

  std::size_t uncertainty = 0;
  for (const auto id : result.expanded) {
    uncertainty += graph[id].uncertain.size();
  }
  if (uncertainty == 0) {
    return;
  }
  std::cout << "Uncertain call sites in expanded definitions: " << uncertainty << '\n';
  std::size_t shown = 0;
  for (const auto id : result.expanded) {
    for (const auto &call : graph[id].uncertain) {
      if (shown == max_uncertainty_examples) {
        std::cout << "  " << uncertainty - shown << " more\n";
        return;
      }
      std::cout << "  ";
      location(graph[id].file->path, call.call->line, call.call->column);
      std::cout << "  " << sq::detail::display_text(call.call->callee) << "  " << call.reason
                << '\n';
      ++shown;
    }
  }
}
} // namespace

int main(int argc, char **argv) {
  if (argc != 5) {
    std::cerr << "Usage: sourcequery-routes ROOT FROM TO AVOID\n"
                 "Use exact index-relative PATH:LINE:COLUMN definition anchors.\n";
    return 2;
  }
  try {
    const auto files = sq::discover(argv[1], std::cerr);
    const auto graph = build_graph(files);
    const auto origin = locate(graph, anchor(argv[2]));
    const auto target = locate(graph, anchor(argv[3]));
    const auto excluded = locate(graph, anchor(argv[4]));

    std::cout << "Shortest modeled route\n";
    print_search(graph, origin, shortest(graph, origin, target));
    std::cout << "\nShortest modeled route avoiding ";
    definition(graph[excluded]);
    std::cout << '\n';
    if (excluded == origin || excluded == target) {
      std::cout << "No route in the modeled graph. The excluded waypoint is an endpoint.\n";
    } else {
      print_search(graph, origin, shortest(graph, origin, target, excluded));
    }
  } catch (const std::exception &error) {
    sq::detail::diagnostic(std::cerr, "Error", error.what());
    return 1;
  }
}
