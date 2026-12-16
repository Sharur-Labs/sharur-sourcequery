#!/usr/bin/env python3
"""Compare legacy query output and independently verify the GRAPH CLI."""

import argparse
from collections import Counter
import json
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile
from time import perf_counter

from desktop_parity import ROOT, compare, require, run


ENTRY = "app/entry.js"
HELPER = "lib/helper.js"
JAVA = "Worker.java"
ISOLATED = 'nested/quoted "雪"\\folder/lone.js'
EMPTY = "nested/empty.js"

SOURCES = {
    ENTRY: "import { ping, forward } from '../lib/helper.js';\n"
           "function begin(value) { ping(); ping(); forward(value); cycleA(value); missing(); unknown.method(); }\n"
           "function cycleA(value) { cycleB(value); forward(value); }\n"
           "function cycleB(value) { cycleA(value); }\n",
    HELPER: "export function ping() {}\n"
            "export function forward(value) { return tail(value); }\n"
            "function tail(value) { return value; }\n",
    JAVA: "class Worker {\n"
          "  void begin(String value) { this.finish(); this.finish(value); }\n"
          "  void finish() {}\n"
          "  void finish(String value) {}\n"
          "}\n"
          "class Stranger { void finish() {} }\n",
    ISOLATED: "function lone() {}\n",
    EMPTY: "// A source file without definitions.\n",
}

FILE_FIELDS = dict(file_id=int, path=str, language=str, functions=int, calls=int, has_errors=bool)
FUNCTION_FIELDS = dict(function_id=int, file_id=int, path=str, name=str, line=int, column=int)
CALL_FIELDS = dict(caller_id=int, target_id=(int, type(None)), callee=str, path=str,
                   line=int, column=int, status=str, hop=int)


def write_sources(root, sources):
    for relative, source in sources.items():
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(source, encoding="utf-8")


def invoke(executable, project, arguments):
    result = run(executable, [project, *arguments])
    require(result.returncode == 0, f"{arguments}: {result.stderr}{result.stdout}")
    return result.stdout


def statements(*queries):
    return [argument for query in queries for argument in ("-q", query)]


def graph_payload(output, fields):
    page = json.loads(output)
    require(type(page) is dict and set(page) == {"rows", "next_offset"}, f"Invalid page: {page}")
    rows, cursor = page["rows"], page["next_offset"]
    require(type(rows) is list and (cursor is None or (type(cursor) is int and cursor > 0)),
            f"Invalid rows or cursor: {page}")
    for row in rows:
        require(type(row) is dict and set(row) == set(fields), f"Wrong row columns: {row}")
        for column, expected in fields.items():
            kinds = expected if isinstance(expected, tuple) else (expected,)
            require(type(row[column]) in kinds, f"Incorrect {column} type: {row}")
    return rows, cursor


def check_legacy(baseline, candidate, project):
    queries = (
        "OVERVIEW", "OVERVIEW SUMMARY", "CALLS FROM 'begin' FILE 'app/entry.js'",
        "CALLS TO 'finish'", "DEFINITIONS 'finish'", "LOCATE 'app/entry.js' LINE 2",
        "TRACE PARAMETER 'value' IN 'begin' FILE 'app/entry.js'",
        "TRACE PARAMETER 'value' IN 'begin' FILE 'Worker.java'",
        "SELECT COUNT(*) AS total FROM files",
    )
    for layout in ("classic", "tree"):
        compare(baseline, candidate, [project, *statements(*queries), "--jobs", "4",
                                      "--strict", "--format", layout])
    compare(baseline, candidate, [project, *statements(*queries), "--jobs", "4",
                                  "--strict", "--status-json"])
    pack = ROOT / "examples/agenda/tour.sql"
    compare(baseline, candidate, [pack.parent, "--pack", pack, "--strict", "--status-json"])
    compare(baseline, candidate, [project, *statements("SELECT * FROM missing_table", "SELECT 42"),
                                  "--jobs", "2", "--strict", "--status-json"], exit_code=1)
    print("PASS  legacy navigation, TRACE, SQL, rule labels, and strict diagnostics")


def check_graph(executable, project):
    def graph(query, fields, *options):
        output = invoke(executable, project, [*statements(query), *options])
        require(len(output.splitlines()) == 1, f"Expected one JSON line for {query}: {output}")
        return graph_payload(output, fields)

    files, cursor = graph("gRaPh jSoN;", FILE_FIELDS)
    require(cursor is None and graph("GRAPH FILES JSON", FILE_FIELDS) == (files, None),
            "Bare GRAPH must list files")
    require(sorted(row["file_id"] for row in files) == list(range(1, len(SOURCES) + 1)),
            f"Invalid file IDs: {files}")
    expected = {ENTRY: ("javascript", 3, 9), HELPER: ("javascript", 3, 1), JAVA: ("java", 4, 2),
                EMPTY: ("javascript", 0, 0), ISOLATED: ("javascript", 1, 0)}
    require({row["path"]: (row["language"], row["functions"], row["calls"]) for row in files} == expected
            and not any(row["has_errors"] for row in files), f"Unexpected file summaries: {files}")

    functions, cursor = graph("GRAPH FUNCTIONS JSON", FUNCTION_FIELDS)
    function_count = sum(count for _, count, _ in expected.values())
    require(cursor is None and sorted(row["function_id"] for row in functions) ==
            list(range(1, function_count + 1)),
            f"Invalid function IDs: {functions}")
    file_ids = {row["path"]: row["file_id"] for row in files}
    require(all(row["file_id"] == file_ids[row["path"]] and row["column"] > 0 for row in functions),
            f"Functions did not join by file ID or have invalid coordinates: {functions}")
    expected_counts = {path: count for path, (_, count, _) in expected.items() if count}
    require(Counter(row["path"] for row in functions) == expected_counts,
            f"Function totals disagree with files: {functions}")
    definition_ids = {(row["path"], row["name"], row["line"]): row["function_id"] for row in functions}
    begin = definition_ids[ENTRY, "begin", 2]
    cycle_a = definition_ids[ENTRY, "cycleA", 3]
    cycle_b = definition_ids[ENTRY, "cycleB", 4]
    ping = definition_ids[HELPER, "ping", 1]
    forward = definition_ids[HELPER, "forward", 2]
    tail = definition_ids[HELPER, "tail", 3]
    java_begin = definition_ids[JAVA, "begin", 2]
    java_finish = definition_ids[JAVA, "finish", 3]
    java_finish_arg = definition_ids[JAVA, "finish", 4]
    stranger_finish = definition_ids[JAVA, "finish", 6]
    lone = definition_ids[ISOLATED, "lone", 1]
    require(graph("GRAPH FUNCTIONS FILE :path JSON", FUNCTION_FIELDS, "--param", f"path={ISOLATED}") ==
            ([row for row in functions if row["function_id"] == lone], None),
            "File filtering failed on a path with quotes, Unicode and a backslash")
    require(graph(f"GRAPH FUNCTIONS FILE '{EMPTY}' JSON", FUNCTION_FIELDS) == ([], None),
            "A file with no functions should return an empty page")
    java_functions = [row for row in functions if row["path"] == JAVA]
    require(graph(f"GRAPH FUNCTIONS FILE '{JAVA}' LIMIT :limit OFFSET :offset JSON", FUNCTION_FIELDS,
                  "--param", "limit=2", "--param", "offset=1") == (java_functions[1:3], 3),
            "The page must apply after file filtering")

    calls, cursor = graph("GRAPH CALLS JSON", CALL_FIELDS)
    require(cursor is None and all(row["hop"] == 1 for row in calls), f"Invalid unfocused call page: {calls}")
    paths = {row["function_id"]: row["path"] for row in functions}
    observed = []
    for row in calls:
        require(row["path"] == paths[row["caller_id"]] and row["column"] > 0,
                f"Invalid call site: {row}")
        line = SOURCES[row["path"]].splitlines()[row["line"] - 1]
        require(line[row["column"] - 1:].startswith(row["callee"]), f"Call coordinate missed callee: {row}")
        observed.append((row["caller_id"], row["target_id"], row["callee"], row["line"], row["status"]))
    require(Counter(observed) == Counter([
        (begin, ping, "ping", 2, "resolved"), (begin, ping, "ping", 2, "resolved"),
        (begin, forward, "forward", 2, "resolved"), (begin, cycle_a, "cycleA", 2, "resolved"),
        (begin, None, "missing", 2, "unresolved"), (begin, None, "unknown.method", 2, "unsupported"),
        (cycle_a, cycle_b, "cycleB", 3, "resolved"), (cycle_a, forward, "forward", 3, "resolved"),
        (cycle_b, cycle_a, "cycleA", 4, "resolved"), (forward, tail, "tail", 2, "resolved"),
        (java_begin, java_finish, "this.finish", 2, "resolved"),
        (java_begin, java_finish_arg, "this.finish", 2, "resolved"),
    ]), f"Incorrect call targets or locations: {calls}")
    require(len({(row["path"], row["line"], row["column"]) for row in calls}) == len(calls),
            f"Call sites must have distinct coordinates: {calls}")
    print("PASS  JSON types and joins, file counts, escaping, isolated files and functions, and Java/JS targets")

    def with_hops(classified):
        return [dict(row, hop=classified[row["caller_id"]]) for row in calls
                if row["caller_id"] in classified]

    # Starting at one overload, the other is two hops away via their shared caller.
    around, cursor = graph(f"GRAPH CALLS AROUND {java_finish} HOPS 2 JSON", CALL_FIELDS)
    require(cursor is None and [(row["caller_id"], row["target_id"], row["hop"]) for row in around]
            == [(java_begin, java_finish, 1), (java_begin, java_finish_arg, 2)],
            "AROUND must find siblings while preserving the original call directions")
    direct, cursor = graph("GRAPH CALLS FROM :id JSON", CALL_FIELDS, "--param", f"id={begin}")
    require(cursor is None and direct == with_hops({begin: 1}), "Omitted HOPS must be one")
    outbound, cursor = graph(f"GRAPH CALLS FROM {begin} HOPS 20 JSON", CALL_FIELDS)

    def site(row):
        return row["path"], row["line"], row["column"]

    require(cursor is None and sorted(outbound, key=site) ==
            sorted(with_hops({begin: 1, forward: 2, cycle_a: 2, cycle_b: 3}), key=site)
            and [row["hop"] for row in outbound] == sorted(row["hop"] for row in outbound),
            f"Forward walk did not yield every site once at its shortest hop: {outbound}")
    require(graph(f"GRAPH CALLS FROM {begin} HOPS 2 JSON", CALL_FIELDS) ==
            ([row for row in outbound if row["hop"] <= 2], None), "HOPS must bound the walk")
    inbound, cursor = graph(f"GRAPH CALLS TO {cycle_b} HOPS 20 JSON", CALL_FIELDS)
    require(cursor is None and sorted((row["hop"], row["caller_id"], row["target_id"]) for row in inbound) ==
            sorted([(1, cycle_a, cycle_b), (2, begin, cycle_a), (2, cycle_b, cycle_a)])
            and [row["hop"] for row in inbound] == sorted(row["hop"] for row in inbound),
            f"Reverse cycle did not yield every site once in breadth-first order: {inbound}")
    for direction, identity in (("FROM", lone), ("TO", lone), ("TO", stranger_finish)):
        require(graph(f"GRAPH CALLS {direction} {identity} JSON", CALL_FIELDS) == ([], None),
                f"Unexpected call edges {direction} {identity}")

    for offset in [*range(0, len(outbound), 2), len(outbound), len(outbound) + 1]:
        rows, cursor = graph(f"GRAPH CALLS FROM {begin} HOPS 20 LIMIT 2 OFFSET {offset} JSON", CALL_FIELDS)
        expected_cursor = offset + 2 if offset + 2 < len(outbound) else None
        require(rows == outbound[offset:offset + 2] and cursor == expected_cursor,
                f"Wrong traversal page at offset {offset}: {rows}, {cursor}")
    print("PASS  cycle-safe forward/reverse BFS, duplicate call sites, bindings, and pagination")

    return files, functions, calls


def check_readers(executable, project, expected):
    queries = ("GRAPH FILES JSON", "GRAPH FUNCTIONS JSON", "GRAPH CALLS JSON") * 2
    pack = project / "graph.sql"
    pack.write_text(";\n".join(queries) + ";\n", encoding="utf-8")
    sequential = invoke(executable, project, ["--pack", pack, "--jobs", "1"])
    parallel = invoke(executable, project, ["--pack", pack, "--jobs", "6"])
    require(sequential == parallel, "Parallel readers changed GRAPH JSON output or row IDs")
    lines = parallel.splitlines()
    require(len(lines) == len(queries), f"Expected one JSON line per statement: {lines}")
    for line, fields, rows in zip(lines, (FILE_FIELDS, FUNCTION_FIELDS, CALL_FIELDS) * 2, expected * 2):
        require(graph_payload(line, fields) == (rows, None), "Reader output differs from standalone GRAPH")

    mixed = statements("GRAPH FUNCTIONS JSON", "SELECT COUNT(*) FROM files", "GRAPH CALLS LIMIT 1 JSON")
    output = invoke(executable, project, [*mixed, "--status-json", "--jobs", "3"])
    coverage, *statuses = map(json.loads, output.splitlines())
    require(coverage == {"type": "coverage", "indexed_files": len(expected[0]), "parse_error_files": 0,
                         "discovery_warnings": 0, "complete": True}, f"Invalid coverage: {coverage}")
    require([(status["type"], status["index"], status["status"], status["rows"]) for status in statuses] ==
            [("query", 1, "ok", len(expected[1])), ("query", 2, "ok", 1), ("query", 3, "truncated", 1)],
            f"Invalid mixed query statuses: {statuses}")
    print("PASS  ordered sequential and parallel query packs and mixed --status-json")


def check_lifecycle(baseline, candidate):
    project = ROOT / "examples/lifecycle"
    lifecycle = "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 TO 'board.js' LINE 1 COLUMN 22"
    compare(baseline, candidate, [project, *statements(lifecycle)])
    graph = "GRAPH CALLS JSON"
    expected = invoke(candidate, project, statements(graph)).strip()
    output = invoke(candidate, project, [*statements(lifecycle, graph, lifecycle, graph), "--jobs", "1"])
    require([line for line in output.splitlines() if line.startswith('{"rows":')] == [expected, expected],
            "LIFECYCLE before GRAPH changed the graph payload in a single reader")
    print("PASS  GRAPH after LIFECYCLE in the same reader")


def check_query_errors(executable, project):
    arguments = statements("GRAPH FILES LIMIT 1001 JSON", "GRAPH FILES LIMIT 0 JSON",
                           "GRAPH CALLS FROM 1 HOPS 0 JSON", "GRAPH CALLS FROM 9999 JSON",
                           "GRAPH FILES LIMIT 1 OFFSET 9000 JSON")
    result = run(executable, [project, *arguments, "--jobs", "4"])
    require(result.returncode == 1 and len(result.stderr.splitlines()) == 4,
            f"Expected four GRAPH errors: {result.returncode}, {result.stderr}")
    require(len(result.stdout.splitlines()) == 1 and graph_payload(result.stdout, FILE_FIELDS) == ([], None),
            f"Errors changed the JSON stream or a later statement: {result.stdout}")
    print("PASS  invalid limits, hop count and function ID, and query pack continuation")


def check_pagination_limits(executable, project):
    count = 1003
    write_sources(project, {"many.js": "".join(f"function node{i}() {{}}\n" for i in range(count)),
                            "broken.js": "function {\n"})
    windows = [("", (100, 100)), ("LIMIT 1000", (1000, 1000)), ("LIMIT 1000 OFFSET 1000", (3, None))]
    pages = []
    for window, expected in windows:
        output = invoke(executable, project, statements(f"GRAPH FUNCTIONS {window} JSON"))
        rows, cursor = graph_payload(output, FUNCTION_FIELDS)
        require((len(rows), cursor) == expected, f"Wrong row count or cursor for {window!r}")
        pages.append(rows)
    require(pages[0] == pages[1][:100], "Default limit changed the first 100 rows")
    require(sorted(row["function_id"] for row in pages[1] + pages[2]) == list(range(1, count + 1)),
            "Explicit pagination overlaps or skips functions")
    files, cursor = graph_payload(invoke(executable, project, statements("GRAPH FILES JSON")), FILE_FIELDS)
    require(cursor is None and {row["path"]: row["has_errors"] for row in files} ==
            {"broken.js": True, "many.js": False}, f"Incorrect parse error flags: {files}")
    print("PASS  default and maximum page sizes, final page, and parse error coverage")


def check_scale(baseline, candidate, project, files):
    for i in range(files):
        path = f"group{i // 100:03}/module{i:05}.js"
        source = f"function caller{i}() {{ callee{i}(); }}\nfunction callee{i}() {{}}\n"
        write_sources(project, {path: source})
    legacy = statements("SELECT COUNT(*) AS total FROM files")
    graph = statements("GRAPH CALLS LIMIT 1000 JSON")
    compare(baseline, candidate, [project, *legacy])
    outputs = {}
    samples = {"baseline SQL": [], "candidate SQL": [], "candidate GRAPH": []}
    commands = [("baseline SQL", baseline, legacy), ("candidate SQL", candidate, legacy),
                ("candidate GRAPH", candidate, graph)]
    for order in (commands, reversed(commands), commands):
        for label, executable, arguments in order:
            started = perf_counter()
            outputs[label] = invoke(executable, project, arguments)
            samples[label].append(perf_counter() - started)
    rows, cursor = graph_payload(outputs["candidate GRAPH"], CALL_FIELDS)
    require((len(rows), cursor) == (min(files, 1000), 1000 if files > 1000 else None)
            and all(row["status"] == "resolved" for row in rows), "Invalid generated-project GRAPH page")
    query = "GRAPH CALLS LIMIT 1000 JSON"
    parallel = invoke(candidate, project, [*statements(query, "GRAPH FILES LIMIT 1 JSON", query), "--jobs", "3"])
    first, _, last = parallel.splitlines()
    require(first == last == outputs["candidate GRAPH"].strip(), "Generated-project readers changed the call page")
    timings = ", ".join(f"{label} {median(values):.3f} s" for label, values in samples.items())
    print(f"PASS  generated project ({files} files, {2 * files} functions, {files} calls), median of 3: {timings}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path, help="CLI executable built before GRAPH")
    parser.add_argument("candidate", type=Path, help="CLI executable with GRAPH")
    parser.add_argument("--scale-files", type=int, default=0, help="Generate this many files for a timing smoke")
    args = parser.parse_args()
    if args.scale_files < 0:
        parser.error("--scale-files must be nonnegative")
    baseline, candidate = args.baseline.resolve(), args.candidate.resolve()

    try:
        require(not baseline.samefile(candidate), "Pass two independent CLI executables")
        with tempfile.TemporaryDirectory(prefix="sourcequery-code-graph-") as directory:
            root = Path(directory)
            project = root / "fixture"
            write_sources(project, SOURCES)
            check_legacy(baseline, candidate, project)
            check_readers(candidate, project, check_graph(candidate, project))
            check_lifecycle(baseline, candidate)
            check_query_errors(candidate, project)
            check_pagination_limits(candidate, root / "paging")
            if args.scale_files:
                check_scale(baseline, candidate, root / "scale", args.scale_files)
    except (KeyError, OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"Code Graph A/B failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
