#!/usr/bin/env python3
"""Compare static call targets on the same source snapshot with two GRAPH-capable CLIs.

Example:
    python3 tests/ab/static_resolution.py /tmp/sq-before build/sourcequery /tmp/source-snapshot

Use --controls cpp-receivers when the baseline already supports typed C++ receivers.
"""

import argparse
from collections import Counter
from dataclasses import dataclass
import linecache
from pathlib import Path
import random
import subprocess
import sys
import tempfile

from code_graph import CALL_FIELDS, FILE_FIELDS, FUNCTION_FIELDS, graph_payload, statements, write_sources
from desktop_parity import require, run


FIXTURE = {
    "derived.hpp": """namespace external { struct Widget {}; }
namespace gui {
class Window final : public external::Widget {
 public:
  void run();
  void member();
};
}
""",
    "derived.cpp": """#include "derived.hpp"
namespace gui {
namespace { void helper() {} } // target cpp_helper
void Window::run() {
  helper(); // keep cpp_helper
  member(); // keep cpp_member
}
void Window::member() {} // target cpp_member
}
""",
    "methods.cpp": """namespace api {
struct Worker {
  void finish() {} // target cpp_finish
  void step() {
    finish(); // gain cpp_finish
    this->finish(); // gain cpp_finish
  }
};
struct External { void finish(); };
struct Overloads { void finish() {} void finish(int value) {} };
void by_reference(Worker &worker) { worker.finish(); } // gain cpp_finish
void by_pointer(Worker *worker) { worker->finish(); } // gain cpp_finish
void declaration_only(External &worker) { worker.finish(); } // no-target
void overloaded(Overloads &worker) { worker.finish(); } // no-target
void inferred(Worker &worker) {
  auto &alias = worker;
  alias.finish(); // no-target
}
}
""",
    "methods.py": """def helper(value):  # target python_helper
    return value

def independent(value):
    helper(value)  # keep python_helper

class Worker:
    def step(self, value):
        self.finish(value)  # gain python_finish
        helper(value)  # gain python_helper

    def finish(self, value):  # target python_finish
        return value

    def replaced(self, replacement, value):
        self = replacement
        self.finish(value)  # no-target

class Base:
    pass

class Derived(Base):
    def step(self, value):
        self.finish(value)  # no-target

    def finish(self, value):
        return value
""",
    "methods.js": """function helper(value) { return value; } // target js_helper
function independent(value) { helper(value); } // keep js_helper

class Worker {
  step(value) {
    this.#finish(value); // gain js_finish
    helper(value); // gain js_helper
    this.publicFinish(value); // no-target
    this['publicFinish'](value); // no-target
  }

  #finish(value) { return value; } // target js_finish
  publicFinish(value) { return value; }
  shadowed(helper, value) { helper(value); } // no-target
}
""",
}

CPP_RECEIVER_FIXTURE = {
    "receiver.hpp": """#pragma once
namespace api {
struct Worker {
  void finish() {} // target worker_finish
};
struct Other {
  void finish() {} // target other_finish
};
struct VirtualWorker {
  virtual void finish() {}
};
struct Holder {
  Worker value;
  Worker *pointer;
  Worker buffer[1];
  VirtualWorker *virtual_worker;
  void visit(Other &other) {
    value.finish(); // gain worker_finish
    this->pointer->finish(); // gain worker_finish
    {
      auto &value = other;
      value.finish(); // no-target
    }
    value.finish(); // gain worker_finish
    this->buffer[0].finish(); // no-target
    this->virtual_worker->finish(); // no-target
  }
};
struct Container { Holder holder; };
}
""",
    "receiver.cpp": """#include "receiver.hpp"
namespace api {
Worker snapshot(int = 0) { return {}; } // target snapshot
Worker *snapshot_pointer() { return nullptr; }
Worker unavailable();
Worker overloaded() { return {}; }
Other overloaded(int) { return {}; }
void factories() {
  auto value = snapshot(); // keep snapshot
  value.finish(); // gain worker_finish
  auto pointer = snapshot_pointer();
  pointer->finish(); // gain worker_finish
  auto external = unavailable();
  external.finish(); // no-target
  auto ambiguous = overloaded();
  ambiguous.finish(); // no-target
}
void indirect(Other (*snapshot)()) {
  auto value = snapshot(); // no-target
  value.finish(); // no-target
}
void fields(Holder &object, Holder *pointer, Container &container, Other &other) {
  object.value.finish(); // gain worker_finish
  pointer->pointer->finish(); // gain worker_finish
  container.holder.value.finish(); // gain worker_finish
  other.finish(); // keep other_finish
}
}
""",
}


@dataclass(frozen=True)
class Definition:
    path: str
    line: int
    column: int
    name: str

    def __str__(self):
        return f"{self.path}:{self.line}:{self.column} {self.name}"


@dataclass(frozen=True)
class Site:
    path: str
    line: int
    column: int
    callee: str
    caller: Definition

    def __str__(self):
        return f"{self.path}:{self.line}:{self.column} {self.caller.name} → {self.callee}"


@dataclass(frozen=True)
class Resolution:
    status: str
    target: Definition | None

    def __str__(self):
        return str(self.target) if self.target else self.status


def pages(executable, project, queries, fields):
    result = run(executable, [project, *statements(*queries)])
    require(result.returncode == 0,
            f"{executable} exited with status {result.returncode}\n{result.stderr}{result.stdout}")
    output = result.stdout.rstrip("\n").split("\n") if result.stdout else []
    require(len(output) == len(queries),
            f"Expected {len(queries)} JSON pages from {executable}, got {len(output)}")
    return [graph_payload(line, fields) for line in output]


def read_rows(executable, project, view, fields, page_size, count=None):
    def query(offset):
        return f"GRAPH {view} LIMIT {page_size} OFFSET {offset} JSON"

    rows = []
    if count is None:
        offset = 0
        while offset is not None:
            [(page, cursor)] = pages(executable, project, [query(offset)], fields)
            full_page = len(page) == page_size and cursor == offset + page_size
            require(len(page) <= page_size and (cursor is None or full_page),
                    f"{view}: invalid cursor {cursor} after {len(page)} rows at offset {offset}")
            rows.extend(page)
            offset = cursor
        return rows

    # File row totals let all pages for one view run against the same CLI snapshot.
    offsets = range(0, max(1, count), page_size)
    queries = [query(offset) for offset in offsets]
    for offset, (page, cursor) in zip(offsets, pages(executable, project, queries, fields)):
        end = offset + len(page)
        require(end == min(offset + page_size, count) and cursor == (end if end < count else None),
                f"{view}: invalid row count or cursor at offset {offset} of {count}")
        rows.extend(page)
    return rows


def snapshot(executable, project, page_size):
    files = read_rows(executable, project, "FILES", FILE_FIELDS, page_size)
    functions = read_rows(executable, project, "FUNCTIONS", FUNCTION_FIELDS, page_size,
                          sum(row["functions"] for row in files))
    calls = read_rows(executable, project, "CALLS", CALL_FIELDS, page_size, sum(row["calls"] for row in files))
    definitions = {row["function_id"]: Definition(row["path"], row["line"], row["column"], row["name"])
                   for row in functions}
    require(len(definitions) == len(functions), "Duplicate function IDs across pages")
    sites = []
    resolutions = []
    for row in calls:
        caller = definitions[row["caller_id"]]
        require(row["path"] == caller.path and row["hop"] == 1, f"Invalid unfocused call row {row}")
        sites.append(Site(row["path"], row["line"], row["column"], row["callee"], caller))
        target = None if row["target_id"] is None else definitions[row["target_id"]]
        require(row["status"] in {"unresolved", "unsupported", "ambiguous", "resolved"} and
                ((target is not None) == (row["status"] == "resolved")), f"Invalid resolution status {row}")
        resolutions.append(Resolution(row["status"], target))
    return files, list(definitions.values()), sites, resolutions


def compare_sites(baseline, candidate, project, page_size):
    before_files, before_definitions, before_sites, before = snapshot(baseline, project, page_size)
    after_files, after_definitions, after_sites, after = snapshot(candidate, project, page_size)
    if before_sites != after_sites:
        missing = Counter(before_sites) - Counter(after_sites)
        added = Counter(after_sites) - Counter(before_sites)
        if missing or added:
            raise ValueError(f"Call sites changed ({sum(missing.values())} missing, {sum(added.values())} added)\n"
                             f"Missing examples {[str(site) for site in list(missing)[:5]]}\n"
                             f"Added examples {[str(site) for site in list(added)[:5]]}")
        raise ValueError("Call-site order changed across pages")
    require(before_files == after_files, "Indexed file rows changed")
    require(before_definitions == after_definitions, "Indexed function definitions changed")
    languages = {row["path"]: row["language"] for row in before_files}
    return before_sites, before, after, languages


def check_controls(baseline, candidate, fixture):
    with tempfile.TemporaryDirectory(prefix="sourcequery-static-resolution-") as directory:
        project = Path(directory)
        write_sources(project, fixture)
        sites, before, after, _ = compare_sites(baseline, candidate, project, page_size=3)

    locations = {}
    expectations = {}
    for path, source in fixture.items():
        delimiter = "# " if path.endswith(".py") else "// "
        for line, text in enumerate(source.splitlines(), 1):
            marker = text.partition(delimiter)[2].split()
            if not marker:
                continue
            if marker[0] == "target":
                locations[marker[1]] = (path, line)
            elif marker[0] in {"gain", "keep", "no-target"}:
                expectations[path, line] = marker

    tested = Counter()
    for site, old, new in zip(sites, before, after):
        marker = expectations.get((site.path, site.line))
        if marker is None:
            continue
        action = marker[0]
        expected_new = None if action == "no-target" else locations[marker[1]]
        expected_old = expected_new if action == "keep" else None
        actual = tuple((entry.target.path, entry.target.line) if entry.target else None for entry in (old, new))
        require(actual == (expected_old, expected_new),
                f"Control {site}: {old} → {new}, expected locations {expected_old} → {expected_new}")
        tested[site.path, site.line] += 1
    require(tested == Counter(expectations.keys()), f"Expected one site for each control, saw {tested}")
    control_counts = Counter(marker[0] for marker in expectations.values())
    print(f"PASS  controls ({control_counts['gain']} gains, {control_counts['keep']} preserved targets, "
          f"{control_counts['no-target']} with no static target)")


def show_changes(project, sites, before, after, languages, sample_size):
    gains = []
    losses = []
    retargets = []
    transitions = Counter()
    for site, old, new in zip(sites, before, after):
        if old.status != new.status:
            transitions[languages[site.path], old.status, new.status] += 1
        if old.target == new.target:
            continue
        change = (site, old, new)
        if old.target is None:
            gains.append(change)
        elif new.target is None:
            losses.append(change)
        else:
            retargets.append(change)

    resolved_before = sum(resolution.target is not None for resolution in before)
    resolved_after = sum(resolution.target is not None for resolution in after)
    print(f"PASS  {len(sites)} stable call sites across {len(languages)} indexed files")
    print(f"Resolved {resolved_before} → {resolved_after} ({resolved_after - resolved_before:+d})")
    print(f"Changes {len(gains)} gained, {len(losses)} lost, {len(retargets)} retargeted")
    for (language, old, new), count in sorted(transitions.items()):
        print(f"  {count:5d} {language} {old} → {new}")
    randomizer = random.Random(0)
    for label, changes in (("Gained", gains), ("Lost", losses), ("Retargeted", retargets)):
        sample = sorted(randomizer.sample(range(len(changes)), min(sample_size, len(changes))))
        if not sample:
            continue
        print(f"{label} samples ({len(sample)} of {len(changes)})")
        for index in sample:
            site, old, new = changes[index]
            print(f"  {site}\n    {old} → {new}")
            locations = [(site.path, site.line)]
            locations.extend((entry.target.path, entry.target.line) for entry in (old, new) if entry.target)
            for path, line in locations:
                print(f"    {linecache.getline(str(project / path), line).strip()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("project", type=Path, help="Fixed source snapshot to index with both binaries")
    parser.add_argument("--page-size", type=int, default=1000)
    parser.add_argument("--sample", type=int, default=12, help="Sample size per kind of target change")
    parser.add_argument("--expect-baseline", type=int, nargs=2, metavar=("RESOLVED", "SITES"))
    parser.add_argument("--controls", choices=("static", "cpp-receivers"), default="static",
                        help="Select the controlled fixture for the two builds")
    args = parser.parse_args()
    if not 1 <= args.page_size <= 1000 or args.sample < 0:
        parser.error("--page-size must be in [1, 1000] and --sample must be nonnegative")

    baseline, candidate, project = (path.resolve() for path in (args.baseline, args.candidate, args.project))
    try:
        require(not baseline.samefile(candidate), "Pass two independent CLI executables")
        require(project.is_dir(), f"Missing source snapshot {project}")
        sites, before, after, languages = compare_sites(baseline, candidate, project, args.page_size)
        if args.expect_baseline:
            observed = [sum(entry.target is not None for entry in before), len(sites)]
            require(observed == args.expect_baseline,
                    f"Baseline resolved/sites {observed}, expected {args.expect_baseline}")
        show_changes(project, sites, before, after, languages, args.sample)
        if args.controls == "cpp-receivers":
            require(all(old.target is None or old.target == new.target for old, new in zip(before, after)),
                    "C++ receiver inference lost or changed a baseline target")
        fixture = CPP_RECEIVER_FIXTURE if args.controls == "cpp-receivers" else FIXTURE
        check_controls(baseline, candidate, fixture)
    except (KeyError, OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"Static resolution A/B failed. {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
