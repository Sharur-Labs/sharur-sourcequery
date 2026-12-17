#include "lifecycle.hpp"

#include "flow.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>

namespace sq {
namespace {
using Id = std::uint32_t;
constexpr Id none = std::numeric_limits<Id>::max();

Id index_of(std::size_t size) {
  if (size >= none) {
    throw std::length_error("Lifecycle index capacity exceeded.");
  }
  return static_cast<Id>(size);
}

class Text {
public:
  Id intern(std::string_view value) {
    if (value.empty()) {
      return 0;
    }
    const auto found = ids_.find(value);
    if (found != ids_.end()) {
      return found->second;
    }
    const auto id = index_of(values_.size());
    values_.emplace_back(value);
    ids_.emplace(values_.back(), id);
    return id;
  }

  [[nodiscard]] const std::string &get(Id id) const { return values_[id]; }

  void freeze() { decltype(ids_){}.swap(ids_); }

private:
  std::deque<std::string> values_{{}};
  std::unordered_map<std::string_view, Id> ids_;
};

enum class Kind : std::uint8_t { parameter, assignment, argument, returned, call_result, join };

std::string_view kind_name(Kind kind) {
  switch (kind) {
  case Kind::parameter:
    return "parameter";
  case Kind::assignment:
    return "assignment";
  case Kind::argument:
    return "argument";
  case Kind::returned:
    return "return";
  case Kind::call_result:
    return "call_result";
  case Kind::join:
    return "join";
  }
  return {};
}

struct Point {
  Id function, symbol, detail, branches;
  int line, column, position;
  Kind kind;
  bool active = true;
  Id first_edge = none, last_edge = none, stop = 0;
};

struct Edge {
  Id target, call, next = none;
};

struct Receiver {
  Id call, next = none;
};

struct Definition {
  Id path, name;
  Id first_receiver = none, last_receiver = none;
};

std::string snippet(std::string_view text) {
  if (text.size() <= lifecycle_preview_bytes) {
    return std::string(text);
  }
  auto end = lifecycle_preview_bytes;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) {
    --end;
  }
  return std::string(text.substr(0, end)) + "…";
}

std::string branch_text(const BranchPath &path, std::string result) {
  for (const auto &arm : path) {
    if (!result.empty()) {
      result += " > ";
    }
    result += arm.label;
    result += ' ' + std::to_string(arm.line) + ':' + std::to_string(arm.column);
  }
  return result;
}

std::string references(const Identifiers &names) {
  if (names.single()) {
    return snippet(names.front());
  }
  std::string detail;
  for (const auto &name : names) {
    if (!detail.empty()) {
      detail += ", ";
    }
    detail += name;
    if (detail.size() > lifecycle_preview_bytes) {
      break;
    }
  }
  return snippet(detail);
}

std::string_view sole_identifier(const Identifiers &names) {
  return names.single() ? std::string_view(names.front()) : std::string_view{};
}

class Graph {
  friend class IndexBuilder;
  friend class Walker;

  Text text;
  std::vector<Point> points;
  std::vector<Definition> definitions;
  std::vector<Edge> edges;
  std::vector<Receiver> receivers;
  std::unordered_map<std::string_view, std::vector<Id>> anchors;

public:
  Id add_point(Id function, Kind kind, int line, int column, std::string_view symbol,
               std::string_view detail = {}, std::string_view branches = {}, int position = 0) {
    const auto id = index_of(points.size());
    const auto symbol_id = text.intern(symbol);
    const auto detail_id = symbol == detail ? symbol_id : text.intern(detail);
    points.push_back({function, symbol_id, detail_id, text.intern(branches), line, column, position,
                      kind});
    return id;
  }

  void add_edge(Id source, Id target, Id call = none) {
    const auto index = index_of(edges.size());
    auto &point = points[source];
    if (point.last_edge == none) {
      point.first_edge = index;
    } else {
      edges[point.last_edge].next = index;
    }
    point.last_edge = index;
    edges.push_back({target, call});
  }

  void deactivate(Id point) { points[point].active = false; }

  void add_receiver(Id function, Id call) {
    const auto index = index_of(receivers.size());
    auto &item = definitions[function];
    if (item.last_receiver == none) {
      item.first_receiver = index;
    } else {
      receivers[item.last_receiver].next = index;
    }
    item.last_receiver = index;
    receivers.push_back({call});
  }

  [[nodiscard]] std::pair<int, int> coordinate(Id id) const {
    const auto &point = points[id];
    return {point.line, point.column};
  }

  void index_anchors(std::string_view path, std::size_t first) {
    if (first == points.size()) {
      return;
    }
    const auto [position, inserted] = anchors.try_emplace(path);
    auto &file = position->second;
    if (inserted) {
      file.reserve(points.size() - first);
    }
    for (auto id = first; id < points.size(); ++id) {
      const auto &point = points[id];
      if (point.kind != Kind::join && point.line > 0 && point.column > 0) {
        file.push_back(static_cast<Id>(id));
      }
    }
  }

  void order_anchors() {
    for (auto &file : anchors) {
      auto &ids = file.second;
      const auto less = [&](Id lhs, Id rhs) { return coordinate(lhs) < coordinate(rhs); };
      std::sort(ids.begin(), ids.end(), less);
    }
  }

  [[nodiscard]] LifecyclePoint display(Id id) const {
    const auto &point = points[id];
    const auto &function = definitions[point.function];
    return {text.get(function.path),
            text.get(function.name),
            std::string(kind_name(point.kind)),
            text.get(point.symbol),
            text.get(point.detail),
            text.get(point.branches),
            point.line,
            point.column,
            point.position};
  }

  [[nodiscard]] Id find(const LifecycleAnchor &anchor, bool allow_inactive = false) const {
    if (anchor.path.empty() || anchor.line <= 0 || anchor.column <= 0) {
      throw std::invalid_argument("Lifecycle anchors require a path, line, and byte column.");
    }
    const auto file = anchors.find(anchor.path);
    Id result = none;
    if (file != anchors.end()) {
      const auto target = std::make_pair(anchor.line, anchor.column);
      const auto &ids = file->second;
      const auto begin = std::lower_bound(ids.begin(), ids.end(), target,
                                          [&](Id id, const auto &at) { return coordinate(id) < at; });
      for (auto next = begin; next != ids.end() && coordinate(*next) == target; ++next) {
        if ((!allow_inactive && !points[*next].active) ||
            (!anchor.symbol.empty() && text.get(points[*next].symbol) != anchor.symbol)) {
          continue;
        }
        if (result != none) {
          throw std::invalid_argument("Multiple lifecycle events share that anchor.");
        }
        result = *next;
      }
    }
    if (result == none) {
      throw std::invalid_argument("No lifecycle event matches " + anchor.path + ':' +
                                  std::to_string(anchor.line) + ':' +
                                  std::to_string(anchor.column));
    }
    return result;
  }
};

struct Binding {
  ByteOffset end;
  Id point;
};

using Stack = std::vector<Binding>;
using Environment = std::map<std::string_view, Stack>;

void expire(Stack &values, ByteOffset offset) {
  while (!values.empty() && values.back().end != 0 && values.back().end <= offset) {
    values.pop_back();
  }
}

struct ArmState {
  const BranchArm *arm;
  Environment updates;
  bool returned = false;
};

struct BranchState {
  ArmState active;
  std::vector<ArmState> alternatives;
};

class Bindings {
public:
  Bindings(Graph &graph, Id function) : graph_(&graph), function_(function) {}

  void seed(std::string_view name, Id point) { root_[name] = {{0, point}}; }

  void returned() {
    if (branches_.empty()) {
      root_returned_ = true;
    } else {
      branches_.back().active.returned = true;
    }
  }

  [[nodiscard]] bool reachable() const {
    return !root_returned_ &&
           std::none_of(branches_.begin(), branches_.end(),
                        [](const BranchState &branch) { return branch.active.returned; });
  }

  void enter(const BranchPath &path) {
    // Keep only an arm's updates, so siblings can read the same incoming bindings.
    std::size_t common = 0;
    while (common < branches_.size() && common < path.size() &&
           branches_[common].active.arm->control_offset == path[common].control_offset &&
           branches_[common].active.arm->offset == path[common].offset) {
      ++common;
    }
    while (branches_.size() > common) {
      auto &branch = branches_.back();
      if (branches_.size() == common + 1 && common < path.size() &&
          branch.active.arm->control_offset == path[common].control_offset) {
        branch.alternatives.push_back(std::move(branch.active));
        branch.active = {&path[common], {}};
        ++common;
        break;
      }
      merge();
    }
    for (; common < path.size(); ++common) {
      branches_.push_back({{&path[common], {}}, {}});
    }
  }

  [[nodiscard]] Id source(std::string_view name, ByteOffset offset) {
    auto *stack = find(name);
    if (stack == nullptr) {
      return none;
    }
    expire(*stack, offset);
    return stack->empty() ? none : stack->back().point;
  }

  void assign(const Assignment &assignment, Id point) {
    auto &current = active();
    auto known = current.find(assignment.name);
    if (known == current.end()) {
      const auto *inherited = find(assignment.name);
      known = current.emplace(assignment.name, inherited != nullptr ? *inherited : Stack{}).first;
    }
    auto &stack = known->second;
    expire(stack, assignment.offset);
    if (!stack.empty() && (assignment.scope_end == 0 || assignment.scope_end == stack.back().end)) {
      stack.back().point = point;
    } else {
      stack.push_back({assignment.scope_end, point});
    }
  }

private:
  [[nodiscard]] Environment &active() {
    return branches_.empty() ? root_ : branches_.back().active.updates;
  }

  Stack *find(std::string_view name) {
    for (auto frame = branches_.rbegin(); frame != branches_.rend(); ++frame) {
      const auto local = frame->active.updates.find(name);
      if (local != frame->active.updates.end()) {
        return &local->second;
      }
    }
    const auto base = root_.find(name);
    return base == root_.end() ? nullptr : &base->second;
  }

  void merge() {
    auto branch = std::move(branches_.back());
    branches_.pop_back();
    branch.alternatives.push_back(std::move(branch.active));
    const auto &first = *branch.alternatives.front().arm;
    ByteOffset end = first.end_offset;
    const bool exhaustive =
        first.label == "do" || first.exhaustive_arms == branch.alternatives.size();
    bool continues = false;
    std::set<std::string_view> changed;
    for (const auto &arm : branch.alternatives) {
      end = std::max(end, arm.arm->end_offset);
      if (arm.returned) {
        continue;
      }
      continues = true;
      for (const auto &update : arm.updates) {
        changed.insert(update.first);
      }
    }
    if (exhaustive && !continues) {
      returned();
      return;
    }

    for (const auto &name : changed) {
      merge_name(name, branch.alternatives, first, end, exhaustive);
    }
  }

  void merge_name(std::string_view name, const std::vector<ArmState> &arms, const BranchArm &first,
                  ByteOffset end, bool exhaustive) {
    std::map<ByteOffset, std::vector<Id>, std::greater<>> versions;
    const auto collect = [&](const Stack &stack) {
      for (const auto &binding : stack) {
        if (binding.end == 0 || binding.end > end) {
          auto &ids = versions[binding.end];
          if (std::find(ids.begin(), ids.end(), binding.point) == ids.end()) {
            ids.push_back(binding.point);
          }
        }
      }
    };
    const auto *inherited = find(name);
    if (!exhaustive && inherited != nullptr) {
      collect(*inherited);
    }
    for (const auto &arm : arms) {
      if (arm.returned) {
        continue;
      }
      const auto value = arm.updates.find(name);
      if (value != arm.updates.end()) {
        collect(value->second);
      } else if (inherited != nullptr) {
        collect(*inherited);
      }
    }
    Stack joined;
    for (const auto &[scope, ids] : versions) {
      auto point = ids.front();
      if (ids.size() > 1) {
        // A join keeps subsequent uses from copying every preceding alternative.
        point = graph_->add_point(function_, Kind::join, first.line, first.column, name,
                                  "possible values after branch");
        for (const auto id : ids) {
          graph_->add_edge(id, point);
        }
      }
      joined.push_back({scope, point});
    }
    if (!joined.empty() && joined.back().end == 0) {
      std::rotate(joined.begin(), std::prev(joined.end()), joined.end());
    }
    active().insert_or_assign(name, std::move(joined));
  }

  Graph *graph_;
  Id function_;
  Environment root_;
  std::vector<BranchState> branches_;
  bool root_returned_ = false;
};

struct Event {
  ByteOffset offset;
  Id point;
  const Identifiers *names;
  const BranchPath *branches;
  const Assignment *assignment = nullptr;
  std::optional<CallSite> result_call = std::nullopt;
  Id exit_order = 0;
};

bool same_arm(const BranchArm &left, const BranchArm &right) {
  return left.control_offset == right.control_offset && left.offset == right.offset;
}

bool same_path(const BranchPath &left, const BranchPath &right) {
  return left.size() == right.size() &&
         std::equal(left.begin(), left.end(), right.begin(), same_arm);
}

using Span = std::pair<ByteOffset, ByteOffset>;
using Spans = std::vector<std::pair<Span, Id>>;

void read_event(Graph &graph, Bindings &bindings, const Spans &spans, const Event &event) {
  if (event.result_call) {
    const auto key = std::make_pair(event.result_call->offset, event.result_call->end_offset);
    const auto call = std::lower_bound(spans.begin(), spans.end(), key,
                                       [](const auto &item, Span span) { return item.first < span; });
    if (call != spans.end() && call->first == key) {
      graph.add_edge(call->second, event.point);
    }
  }
  if (event.names->single()) {
    const auto point = bindings.source(event.names->front(), event.offset);
    if (point != none) {
      graph.add_edge(point, event.point);
    }
    return;
  }
  std::vector<Id> sources;
  for (const auto &name : *event.names) {
    const auto point = bindings.source(name, event.offset);
    if (point != none && std::find(sources.begin(), sources.end(), point) == sources.end()) {
      graph.add_edge(point, event.point);
      sources.push_back(point);
    }
  }
}

void local_edges(Graph &graph, Bindings &bindings, const Spans &spans, std::vector<Event> &events) {
  std::sort(events.begin(), events.end(), [](const Event &left, const Event &right) {
    // Point IDs preserve insertion order and precede return exits at the same
    // offset. Exits keep their original ordering even without a stable sort.
    return std::tie(left.offset, left.point, left.exit_order) <
           std::tie(right.offset, right.point, right.exit_order);
  });
  auto event = events.begin();
  while (event != events.end()) {
    bindings.enter(*event->branches);
    if (event->point == none) {
      if (bindings.reachable()) {
        bindings.returned();
      }
      ++event;
      continue;
    }
    if (!bindings.reachable()) {
      graph.deactivate(event->point);
      ++event;
      continue;
    }
    if (event->names == nullptr) {
      ++event;
      continue;
    }
    if (event->assignment == nullptr) {
      read_event(graph, bindings, spans, *event);
      ++event;
      continue;
    }
    auto after = event;
    while (after != events.end() && after->assignment != nullptr &&
           after->offset == event->offset && same_path(*after->branches, *event->branches)) {
      read_event(graph, bindings, spans, *after++);
    }
    // Targets sharing an assignment offset read the same pre-assignment state.
    while (event != after) {
      bindings.assign(*event->assignment, event->point);
      ++event;
    }
  }
}

struct ArgumentPoints {
  Id input, call;
  bool forwards;
};

struct ReturnExit {
  ByteOffset offset;
  BranchPath branches;
};

ByteOffset exit_offset(const ReturnValue &returned) {
  auto end = std::max(returned.offset, returned.end_offset);
  if (returned.result_call) {
    end = std::max(end, returned.result_call->end_offset);
  }
  return end;
}

void add_exit(std::map<std::pair<int, int>, ReturnExit> &exits, const ReturnValue &returned) {
  const auto end = exit_offset(returned);
  const auto [position, inserted] =
      exits.try_emplace({returned.line, returned.column}, ReturnExit{end, returned.branches});
  if (!inserted) {
    auto &exit = position->second;
    exit.offset = std::max(exit.offset, end);
    // Each returned alternative is evaluated on its own arm. The statement exits
    // their common enclosing path after the full expression has been evaluated.
    const auto first_difference =
        std::mismatch(exit.branches.begin(), exit.branches.end(), returned.branches.begin(),
                      returned.branches.end(), same_arm);
    exit.branches.erase(first_difference.first, exit.branches.end());
  }
}

class IndexBuilder {
public:
  explicit IndexBuilder(Graph &graph) : graph_(&graph) {}

  void build(const std::vector<SourceFile> &files, const LifecycleIndex::TargetVisitor &target) {
    build_points(files);
    connect(files, target);
    graph_->order_anchors();
    graph_->text.freeze();
  }

private:
  void build_points(const std::vector<SourceFile> &files) {
    // Building one function at a time lets the next function reuse sort storage.
    Spans spans;
    std::vector<Event> events;
    for (const auto &file : files) {
      const auto path = graph_->text.intern(file.path);
      const auto first = graph_->points.size();
      for (const auto &function : file.functions) {
        add_function(path, file, function, spans, events);
      }
      graph_->index_anchors(graph_->text.get(path), first);
    }
  }

  void add_function(Id path, const SourceFile &file, const Function &function, Spans &spans,
                    std::vector<Event> &events) {
    const auto id = index_of(graph_->definitions.size());
    graph_->definitions.push_back({path, graph_->text.intern(function.name)});
    definitions_.emplace(&function, id);
    Bindings bindings(*graph_, id);
    for (const auto &parameter : function.parameters) {
      const auto point = graph_->add_point(id, Kind::parameter, parameter.line, parameter.column,
                                           parameter.name, {}, parameter.preprocessor,
                                           parameter.position);
      parameters_.emplace(&parameter, point);
      bindings.seed(parameter.name, point);
    }

    spans.clear();
    events.clear();
    for (const auto &assignment : function.assignments) {
      const auto point = graph_->add_point(id, Kind::assignment, assignment.line, assignment.column,
                                           assignment.name, references(assignment.identifiers),
                                           branch_text(assignment.branches, assignment.preprocessor));
      events.push_back({assignment.offset, point, &assignment.identifiers, &assignment.branches,
                        &assignment, assignment.result_call});
    }
    for (const auto &call : function.calls) {
      const auto branch = branch_text(call.branches, call.preprocessor);
      const auto result = graph_->add_point(id, Kind::call_result, call.line, call.column,
                                            call.callee, snippet(call.callee), branch);
      events.push_back({call.offset, result, nullptr, &call.branches});
      calls_.push_back(result);
      if (call.end_offset > call.offset) {
        spans.emplace_back(std::make_pair(call.offset, call.end_offset), result);
      }
      for (const auto &argument : call.arguments) {
        const auto preview = snippet(argument.text);
        const auto reference = sole_identifier(argument.identifiers);
        const auto symbol = reference.empty() ? std::string_view(preview) : reference;
        const auto point = graph_->add_point(id, Kind::argument, argument.line, argument.column,
                                             symbol, preview, branch, argument.position);
        arguments_.push_back({point, result, forwards_argument(file, call)});
        // Only an exact span models the argument as the complete nested call result.
        const auto length = argument.original_text_length != 0
                                ? argument.original_text_length
                                : static_cast<ByteOffset>(argument.text.size());
        const auto end = argument.offset + length;
        const CallSite span{argument.offset, end};
        events.push_back(
            {argument.offset, point, &argument.identifiers, &call.branches, nullptr, span});
      }
    }
    std::map<std::pair<int, int>, ReturnExit> exits;
    for (const auto &returned : function.returns) {
      const auto point = graph_->add_point(
          id, Kind::returned, returned.line, returned.column, sole_identifier(returned.identifiers),
          references(returned.identifiers), branch_text(returned.branches, returned.preprocessor));
      events.push_back({returned.offset, point, &returned.identifiers, &returned.branches, nullptr,
                        returned.result_call});
    }
    if (function.returns.size() == 1) {
      const auto &returned = function.returns.front();
      events.push_back({exit_offset(returned), none, nullptr, &returned.branches});
    } else {
      for (const auto &returned : function.returns) {
        add_exit(exits, returned);
      }
      Id exit_order = 0;
      for (const auto &[key, exit] : exits) {
        events.push_back({exit.offset, none, nullptr, &exit.branches, nullptr, std::nullopt,
                          exit_order++});
      }
    }
    // Point IDs are insertion ordered, so the first call still wins an exact span tie.
    std::sort(spans.begin(), spans.end());
    local_edges(*graph_, bindings, spans, events);
  }

  void connect(const std::vector<SourceFile> &files, const LifecycleIndex::TargetVisitor &target) {
    // A resolved call receives a return independently of argument binding.
    // Calls and arguments have the same vector order as visit_links, including
    // observations of f() with no arguments.
    std::size_t call_index = 0;
    std::size_t argument_index = 0;
    visit_links(
        files,
        [&](const Link &link) {
          const auto argument = arguments_.at(argument_index++);
          if (!graph_->points[argument.input].active || !graph_->points[argument.call].active) {
            return;
          }
          if (link.target == nullptr) {
            if (argument.forwards && link.status == "unresolved") {
              graph_->add_edge(argument.input, argument.call);
            } else {
              graph_->points[argument.input].stop = graph_->text.intern(link.status);
            }
            return;
          }
          graph_->add_edge(argument.input, parameters_.at(link.target), argument.call);
        },
        [&](const Call &, const CallResolution &resolution) {
          if (target) {
            target(resolution.function ? definitions_.at(resolution.function) + 1 : 0,
                   resolution.status);
          }
          const auto call = calls_.at(call_index++);
          if (resolution.function != nullptr && graph_->points[call].active) {
            graph_->add_receiver(definitions_.at(resolution.function), call);
          }
        });
  }

  std::vector<Id> calls_;
  std::unordered_map<const Function *, Id> definitions_;
  Graph *graph_;
  std::unordered_map<const Parameter *, Id> parameters_;
  std::vector<ArgumentPoints> arguments_;
};

bool empty_anchor(const LifecycleAnchor &anchor) {
  return anchor.path.empty() && anchor.line == 0 && anchor.column == 0 && anchor.symbol.empty();
}

struct Context {
  Id parent, call, formal;
  std::size_t depth;
};

struct State {
  Id point, context;
  std::size_t parent, hop;
  std::string_view status = "not_expanded";
};

class Walker {
public:
  Walker(const Graph &graph, Id destination, std::size_t depth)
      : graph_(&graph), destination_(destination), depth_(depth) {}

  LifecycleResult walk(Id source) {
    pending_.reserve(initial_visits);
    result_.transitions.reserve(initial_visits);
    advance({source, 0, no_visit, 0});
    for (std::size_t head = 0; head < pending_.size(); ++head) {
      if (work_ == max_work || result_.transitions.size() == max_transitions) {
        result_.limited = true;
        break;
      }
      const auto state = pending_[head];
      auto outcome = std::string_view("no_forwarding");
      if (state.point == destination_) {
        outcome = "destination";
        result_.reached = true;
      } else {
        expand(head, state, outcome);
      }
      pending_[head].status = outcome;
    }
    result_.visits.reserve(pending_.size());
    for (std::size_t id = 0; id < pending_.size(); ++id) {
      const auto &state = pending_[id];
      result_.visits.push_back({id, state.hop, graph_->display(state.point),
                                std::string(state.status)});
    }
    return std::move(result_);
  }

private:
  static constexpr std::size_t no_visit = std::numeric_limits<std::size_t>::max();
  static constexpr std::size_t initial_visits = 8;
  static constexpr std::size_t max_visits = 2'000, max_transitions = 8'000, max_work = 16'000,
                               max_call_depth = 16;

  static std::uint64_t state_key(Id point, Id context) {
    return (static_cast<std::uint64_t>(context) << 32) | point;
  }

  [[nodiscard]] std::size_t seen(Id point, Id context) const {
    if (!seen_.empty()) {
      const auto item = seen_.find(state_key(point, context));
      return item == seen_.end() ? no_visit : item->second;
    }
    for (std::size_t id = 0; id < pending_.size(); ++id) {
      if (pending_[id].point == point && pending_[id].context == context) {
        return id;
      }
    }
    return no_visit;
  }

  void advance(State next) {
    const auto id = pending_.size();
    if (id == initial_visits) {
      // Small walks can search the existing queue and avoid allocating a lookup table.
      seen_.reserve(initial_visits * 2);
      for (std::size_t previous = 0; previous < id; ++previous) {
        const auto &state = pending_[previous];
        seen_.emplace(state_key(state.point, state.context), previous);
      }
    }
    if (id >= initial_visits) {
      seen_.emplace(state_key(next.point, next.context), id);
    }
    pending_.push_back(next);
  }

  [[nodiscard]] bool ancestor(std::size_t head, std::size_t candidate) const {
    for (auto current = head; current != no_visit; current = pending_[current].parent) {
      if (current == candidate) {
        return true;
      }
    }
    return false;
  }

  void follow(std::size_t head, Id target, Id context, std::string_view kind,
              std::string_view &outcome) {
    const auto found = seen(target, context);
    if (found != no_visit) {
      if (ancestor(head, found)) {
        result_.transitions.push_back({head, found, "cycle"});
        if (outcome == "no_forwarding") {
          outcome = "cycle";
        }
      } else {
        result_.transitions.push_back({head, found, std::string(kind)});
        outcome = "continues";
      }
      return;
    }
    if (pending_[head].hop == depth_) {
      result_.limited = true;
      if (outcome != "continues") {
        outcome = "depth_limit";
      }
      return;
    }
    if (pending_.size() == max_visits) {
      result_.limited = true;
      if (outcome != "continues") {
        outcome = "visit_limit";
      }
      return;
    }
    result_.transitions.push_back({head, pending_.size(), std::string(kind)});
    advance({target, context, head, pending_[head].hop + 1});
    outcome = "continues";
  }

  bool charge_work(std::string_view &outcome) {
    if (work_ == max_work || result_.transitions.size() == max_transitions) {
      result_.limited = true;
      if (outcome != "continues") {
        outcome = "work_limit";
      }
      return false;
    }
    ++work_;
    return true;
  }

  [[nodiscard]] bool recursive(Id parent, Id call, Id formal) const {
    for (auto current = parent; current != 0; current = contexts_[current].parent) {
      const auto &context = contexts_[current];
      if (context.call == call && context.formal == formal) {
        return true;
      }
    }
    return false;
  }

  Id push_call(Id parent, Id call, Id formal) {
    const auto index = index_of(contexts_.size());
    const auto entry = call_stacks_.try_emplace({parent, call, formal}, index);
    if (entry.second) {
      contexts_.push_back({parent, call, formal, contexts_[parent].depth + 1});
    }
    return entry.first->second;
  }

  void expand(std::size_t head, State state, std::string_view &outcome) {
    const auto &point = graph_->points[state.point];
    if (point.kind == Kind::returned) {
      return_to_call(head, state, point.function, outcome);
      return;
    }
    if (point.stop != 0) {
      outcome = graph_->text.get(point.stop);
    } else if (point.kind == Kind::call_result && point.first_edge == none) {
      outcome = "unused_result";
    }
    for (auto next = point.first_edge; next != none; next = graph_->edges[next].next) {
      if (!charge_work(outcome)) {
        return;
      }
      const auto &edge = graph_->edges[next];
      auto context = state.context;
      if (edge.call != none) {
        if (recursive(context, edge.call, edge.target)) {
          if (outcome != "continues") {
            outcome = "call_cycle";
          }
          continue;
        }
        if (contexts_[context].depth == max_call_depth) {
          result_.limited = true;
          if (outcome != "continues") {
            outcome = "call_depth_limit";
          }
          continue;
        }
        context = push_call(context, edge.call, edge.target);
      }
      follow(head, edge.target, context, kind_name(graph_->points[edge.target].kind), outcome);
    }
  }

  void return_to_call(std::size_t head, State state, Id function, std::string_view &outcome) {
    const auto context = contexts_[state.context];
    if (context.call != none) {
      if (charge_work(outcome)) {
        follow(head, context.call, context.parent, "call_result", outcome);
      }
      return;
    }
    // A walk started inside this function has no selected caller context.
    outcome = "no_linked_caller";
    for (auto next = graph_->definitions[function].first_receiver; next != none;
         next = graph_->receivers[next].next) {
      if (!charge_work(outcome)) {
        return;
      }
      follow(head, graph_->receivers[next].call, 0, "call_result", outcome);
    }
  }

  const Graph *graph_;
  Id destination_;
  std::size_t depth_;
  std::size_t work_ = 0;
  LifecycleResult result_;
  std::vector<State> pending_;
  std::vector<Context> contexts_{{0, none, none, 0}};
  std::unordered_map<std::uint64_t, std::size_t> seen_;
  std::map<std::tuple<Id, Id, Id>, Id> call_stacks_;
};
} // namespace

struct LifecycleIndex::Impl {
  Impl(const std::vector<SourceFile> &files, const TargetVisitor &target) {
    IndexBuilder(graph_).build(files, target);
  }
  [[nodiscard]] const Graph &graph() const { return graph_; }

private:
  Graph graph_;
};

LifecycleIndex::LifecycleIndex(const std::vector<SourceFile> &files, const TargetVisitor &target)
    : impl_(std::make_unique<Impl>(files, target)) {}

LifecycleIndex::~LifecycleIndex() = default;
LifecycleIndex::LifecycleIndex(LifecycleIndex &&) noexcept = default;
LifecycleIndex &LifecycleIndex::operator=(LifecycleIndex &&) noexcept = default;

LifecycleResult LifecycleIndex::walk(const LifecycleAnchor &source,
                                     const LifecycleAnchor &destination, std::size_t depth) const {
  if (depth == 0 || depth > 64) {
    throw std::invalid_argument("Lifecycle depth must be between 1 and 64.");
  }
  const auto &graph = impl_->graph();
  const auto target = empty_anchor(destination) ? none : graph.find(destination, true);
  return Walker(graph, target, depth).walk(graph.find(source));
}
} // namespace sq
