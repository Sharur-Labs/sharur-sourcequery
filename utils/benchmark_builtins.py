#!/usr/bin/env python3
r"""Time individual Sourcequery built-ins against the same generated index.

Example:
    python3 utils/benchmark_builtins.py --baseline /path/to/v0.1.1/sq \
        --release /path/to/v0.2/sq --candidate build/sourcequery \
        --groups 64 --queries 64 --rounds 5 --json /tmp/sq-builtins.json

Fresh-process cases include startup, indexing and the first complete result
for OVERVIEW SUMMARY, LIFECYCLE or TRACE. Each warm mode opens a separate shell,
waits for an indexed SQL response, then times one batch per built-in through
its full CLI output.
Repeated batches include their first execution. Distinct batches use a different
source location or symbol for every query. OVERVIEW SUMMARY has only one query
form and runs in repeated mode. Linux wait4 reports the peak RSS of each process,
including index construction in warm processes. Filesystem caches are retained.
Use `--only cold-lifecycle --only lifecycle` to isolate a feature's timings and
peak RSS. Each JSON workload records its exact script and output hash.
"""

import argparse
from collections import Counter
from contextlib import nullcontext
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory, TemporaryFile
from threading import Thread
from time import perf_counter
from typing import NamedTuple

from benchmark_v02 import (
    DIALECTS,
    DONE,
    READY,
    STEPS,
    compare,
    compare_trace,
    make_corpus,
    marker,
    measure,
    positive,
    read_through,
    require,
    run_cli,
    trace_suffix,
    wait_child,
)


SUMMARY = "overview-summary"
COLD_INDEX = "cold-index"
COLD_WORKLOADS = {
    COLD_INDEX: SUMMARY,
    "cold-lifecycle": "lifecycle",
    "cold-trace": "trace-file",
}
MODES = ("repeated", "distinct")
FILES_PER_GROUP = len(DIALECTS) + 3
# The shared corpus has one extra TSX definition. Each route adds three definitions.
DEFINITIONS_PER_GROUP = len(DIALECTS) * (STEPS + 1) + 4


class Query(NamedTuple):
    statement: str
    anchors: tuple[str, ...]


class Batch(NamedTuple):
    workload: str
    queries: list[Query]

    def script(self, suffix):
        return "".join(
            query.statement + (suffix if query.statement.startswith("TRACE ") else "") + ";\n"
            for query in self.queries
        )

    def check(self, output):
        for text, count in Counter(anchor for query in self.queries for anchor in query.anchors).items():
            require(output.count(text) >= count, f"{self.workload}: expected {count} occurrences of {text!r}")


class WarmResult(NamedTuple):
    seconds: float
    output: str


def make_routes(root, groups):
    """Add independent two-hop cross-file routes to the shared mixed-language fixture."""
    for group in range(groups):
        tag = f"{group:04}"
        route = root / f"catalog_{tag}" / "cards"
        route.mkdir()
        entry, caption, frame = (f"{name}_{tag}" for name in ("entry", "caption", "frame"))
        parameter = f"subject_{tag}"
        declaration = f"export function {entry}({parameter}, title) {{"
        (route / "entry.js").write_text(
            f"import {{ {caption} }} from './caption.js';\n"
            f"{declaration}\n"
            f"    const label = {parameter} + title;\n"
            f"    return {caption}(label);\n"
            "}\n",
            encoding="utf-8",
        )
        (route / "caption.js").write_text(
            f"import {{ {frame} }} from './frame.js';\n"
            f"export function {caption}(input) {{\n"
            "    const caption = input;\n"
            f"    return {frame}(caption);\n"
            "}\n",
            encoding="utf-8",
        )
        (route / "frame.js").write_text(
            f"export function {frame}(value) {{ return value; }}\n",
            encoding="utf-8",
        )
        yield route.relative_to(root).as_posix(), entry, caption, frame, parameter, declaration.index("title") + 1


def navigation_queries(route, entry, caption, frame, parameter, column, file_order):
    origin = f"{route}/entry.js"
    terminal = f"{route}/frame.js"
    terminal_column = len(f"export function {frame}(") + 1
    trace = f"TRACE PARAMETER 'title' IN '{entry}'"
    scoped = f"{trace} FILE '{origin}'"
    return {
        "overview-file": Query(f"OVERVIEW FILE '{origin}'", (origin, f"({parameter}, title)")),
        "overview-page": Query(f"OVERVIEW LIMIT 3 OFFSET {file_order * DEFINITIONS_PER_GROUP}", (origin, terminal)),
        "definitions": Query(f"DEFINITIONS '{entry}'", (origin, entry)),
        "calls-to": Query(f"CALLS TO '{caption}'", (origin, caption)),
        "calls-from": Query(f"CALLS FROM '{entry}'", (origin, caption)),
        "locate-line": Query(f"LOCATE '{origin}' LINE 4", (origin, caption)),
        "locate-parameter": Query(f"LOCATE ':{parameter}'", (origin, parameter)),
        "lifecycle": Query(
            f"LIFECYCLE FROM '{origin}' LINE 2 COLUMN {column} SYMBOL 'title' "
            f"TO '{terminal}' LINE 1 COLUMN {terminal_column} SYMBOL 'value'",
            (origin, terminal, "destination", "reached"),
        ),
        "trace-named": Query(trace, (origin, f"{frame}(value)", "[terminal]")),
        "trace-file": Query(scoped, (origin, f"{frame}(value)", "[terminal]")),
        "trace-to": Query(f"{scoped} TO '{frame}'", (origin, f"{frame}(value)", "[terminal]")),
    }


def make_batches(root, groups, count, selected):
    make_corpus(root, groups)
    ranks = {group: rank for rank, group in enumerate(sorted(range(groups), key=lambda group: f"{group:04}"))}
    queries = {SUMMARY: [Query("OVERVIEW SUMMARY", ("files_with_parse_errors",))]}
    for group, route in enumerate(make_routes(root, groups)):
        if group < count:
            for workload, query in navigation_queries(*route, ranks[group]).items():
                queries.setdefault(workload, []).append(query)
    unknown = selected - (COLD_WORKLOADS.keys() | queries.keys())
    require(not unknown, f"unknown workload(s): {', '.join(sorted(unknown))}")
    return {
        "cold": [
            Batch(workload, [queries[source][0]])
            for workload, source in COLD_WORKLOADS.items() if not selected or workload in selected
        ],
        "repeated": [
            Batch(workload, [cases[0]] * count)
            for workload, cases in queries.items() if not selected or workload in selected
        ],
        "distinct": [
            Batch(workload, cases)
            for workload, cases in queries.items()
            if workload != SUMMARY and (not selected or workload in selected)
        ],
    }


def exchange(process, payload, marker_value, deadline):
    def send():
        try:
            process.stdin.write(payload)
            process.stdin.flush()
        except BrokenPipeError:
            # The reader will report the child exit, with any diagnostics.
            pass

    start = perf_counter()
    sender = Thread(target=send)
    sender.start()
    try:
        output = read_through(process.stdout, b"\n" + marker_value + b"\n", deadline)
        elapsed = perf_counter() - start
    except Exception:
        process.kill()
        raise
    finally:
        sender.join()
    return WarmResult(elapsed, output.decode("utf-8").rpartition("\nbenchmark_phase\n")[0] + "\n")


def measure_warm(binary, root, batches, suffix, timeout):
    deadline = perf_counter() + timeout
    with TemporaryFile() as diagnostics, subprocess.Popen(
        [binary, root], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=diagnostics,
    ) as process:
        try:
            exchange(process, marker(READY), READY, deadline)
            responses = {}
            for batch in batches:
                payload = batch.script(suffix).encode("utf-8") + marker(DONE)
                responses[batch.workload] = exchange(process, payload, DONE, deadline)
            process.stdin.write(b".quit\n")
            process.stdin.close()
            read_through(process.stdout, None, deadline)
            peak = wait_child(process, deadline)
        except Exception as error:
            if process.poll() is None:
                process.kill()
            process.wait()
            diagnostics.seek(0)
            detail = diagnostics.read().decode("utf-8", errors="replace")
            raise RuntimeError(f"{binary}: {error}\n{detail}") from error
        diagnostics.seek(0)
        detail = diagnostics.read().decode("utf-8", errors="replace")
        require(process.returncode == 0 and not detail, f"{binary} exited {process.returncode}: {detail}")
        return responses, peak


def check_coverage(output, groups):
    rows = [line.split() for line in output.splitlines()[2:]]
    expect_languages = {language for _, language in DIALECTS}
    require({row[0] for row in rows} == expect_languages, f"unexpected indexed languages: {rows}")
    require(sum(int(row[1]) for row in rows) == groups * FILES_PER_GROUP, f"unexpected indexed file count: {rows}")
    require(
        sum(int(row[2]) for row in rows) == groups * DEFINITIONS_PER_GROUP,
        f"unexpected indexed definition count: {rows}",
    )
    require(all(row[4] == "0" for row in rows), f"parse errors in generated corpus: {rows}")


def rotated(items, offset):
    pivot = offset % len(items) if items else 0
    return items[pivot:] + items[:pivot]


def describe_build(binary):
    digest = hashlib.sha256()
    with binary.open("rb") as executable:
        for block in iter(lambda: executable.read(1 << 20), b""):
            digest.update(block)
    return {"binary": str(binary), "version": run_cli(binary, ["--version"]).strip(), "sha256": digest.hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--baseline", type=Path, required=True, help="v0.1.1 CLI containing the navigation built-ins")
    parser.add_argument("--release", type=Path, help="existing v0.2 CLI")
    parser.add_argument("--candidate", type=Path, help="candidate CLI")
    parser.add_argument("--groups", type=positive, default=64, help="groups of eleven files")
    parser.add_argument("--queries", type=positive, help="queries per warm batch (default: min(64, groups))")
    parser.add_argument("--rounds", type=positive, default=5)
    parser.add_argument("--timeout", type=positive, default=180, help="deadline in seconds per CLI process")
    parser.add_argument("--only", action="append", default=[], metavar="WORKLOAD", help="run only this workload (repeatable)")
    parser.add_argument("--keep-corpus", type=Path, help="write the corpus to a directory that does not yet exist")
    parser.add_argument("--json", type=Path, help="save query text, sample timings, peak RSS and output hashes")
    args = parser.parse_args()
    if not sys.platform.startswith("linux"):
        parser.error("Linux wait4 is required for comparable peak RSS")
    if args.queries is None:
        args.queries = min(64, args.groups)
    if args.queries > args.groups:
        parser.error("--queries must be no greater than --groups for distinct queries")
    if args.keep_corpus and args.keep_corpus.exists():
        parser.error("--keep-corpus must name a new directory")

    binaries = {
        label: binary.resolve()
        for label, binary in (("baseline", args.baseline), ("release", args.release), ("candidate", args.candidate))
        if binary is not None
    }
    for binary in binaries.values():
        require(os.access(binary, os.X_OK) and binary.is_file(), f"not an executable file: {binary}")
    builds = {label: describe_build(binary) for label, binary in binaries.items()}
    suffixes = {label: trace_suffix(binary) for label, binary in binaries.items()}
    all_labels = list(binaries)
    failures = {}
    outputs = {}
    measurements = {}
    samples = {}
    files = args.groups * FILES_PER_GROUP
    definitions = args.groups * DEFINITIONS_PER_GROUP
    selected = set(args.only)

    def record(mode, workload, label, elapsed, output, peak=None):
        key = mode, workload
        first = outputs.setdefault(key, {}).setdefault(label, output)
        try:
            compare(f"{mode} {workload} ({label}) repeatability", first, output)
        except RuntimeError as error:
            failures.setdefault(f"{mode} {workload} ({label}) repeatability", str(error))
        result = {"seconds": elapsed}
        if peak is not None:
            result["peak_rss_kib"] = peak
        measurements.setdefault(key, {}).setdefault(label, []).append(result)

    corpus = nullcontext(args.keep_corpus) if args.keep_corpus else TemporaryDirectory(prefix="sq-builtins-")
    with corpus as directory:
        root = Path(directory)
        if args.keep_corpus:
            root.mkdir(parents=True)
        batches = make_batches(root, args.groups, args.queries, selected)
        print(
            f"{files:,} files, {definitions:,} definitions, {args.queries} queries per warm batch, "
            f"{args.rounds} rounds",
            flush=True,
        )
        for round_number in range(args.rounds):
            order = rotated(all_labels, round_number)
            for batch in rotated(batches["cold"], round_number):
                for label in order:
                    try:
                        sample = measure(
                            binaries[label], root, batch.script(suffixes[label]), warm=False, timeout=args.timeout,
                        )
                        batch.check(sample.output)
                        if batch.workload == COLD_INDEX:
                            check_coverage(sample.output, args.groups)
                        record("cold", batch.workload, label, sample.seconds, sample.output, sample.peak_rss_kib)
                    except (RuntimeError, OSError, ValueError) as error:
                        failures.setdefault(f"{batch.workload} ({label})", str(error))
            for mode in rotated(MODES, round_number):
                if not batches[mode]:
                    continue
                scheduled = rotated(batches[mode], round_number)
                for label in order:
                    try:
                        responses, peak = measure_warm(binaries[label], root, scheduled, suffixes[label], args.timeout)
                    except (RuntimeError, OSError, ValueError) as error:
                        failures.setdefault(f"{mode} ({label})", str(error))
                        continue
                    samples.setdefault(mode, {}).setdefault(label, []).append(peak)
                    for batch in scheduled:
                        response = responses[batch.workload]
                        try:
                            batch.check(response.output)
                            record(mode, batch.workload, label, response.seconds, response.output)
                        except RuntimeError as error:
                            failures.setdefault(f"{mode} {batch.workload} ({label})", str(error))
            print(f"Round {round_number + 1} complete.", flush=True)

    report = {
        "groups": args.groups, "files": files, "definitions": definitions, "queries_per_batch": args.queries,
        "rounds": args.rounds, "builds": builds, "workloads": {}, "warm_peak_rss_kib": samples, "failures": failures,
    }
    print(f"{'workload':<19} {'mode':<9} {'build':<10} {'median ms':>10} {'min–max ms':>18}")
    for (mode, workload), by_build in measurements.items():
        readings = {}
        report["workloads"][f"{mode}/{workload}"] = readings
        baseline = outputs[(mode, workload)].get("baseline")
        batch = next(item for item in batches[mode] if item.workload == workload)
        for label, data in by_build.items():
            output = outputs[(mode, workload)][label]
            if baseline is not None and label != "baseline":
                try:
                    check = compare_trace if "trace" in workload else compare
                    check(f"{mode} {workload} ({label}) parity", baseline, output)
                except RuntimeError as error:
                    failures.setdefault(f"{mode} {workload} ({label}) parity", str(error))
            times = [sample["seconds"] * 1000 for sample in data]
            interval = f"{min(times):.2f}–{max(times):.2f}"
            print(f"{workload:<19} {mode:<9} {label:<10} {median(times):>10.2f} {interval:>18}")
            readings[label] = {
                "script": batch.script(suffixes[label]),
                "output_sha256": hashlib.sha256(output.encode("utf-8")).hexdigest(),
                "samples": data,
            }
    print("Median peak process RSS includes index construction.")
    for workload in COLD_WORKLOADS:
        for label, data in measurements.get(("cold", workload), {}).items():
            print(f"{workload:<19} {label:<10} {median(sample['peak_rss_kib'] for sample in data) / 1024:>7.2f} MiB")
    for mode, by_build in samples.items():
        for label, data in by_build.items():
            print(f"{mode:<19} {label:<10} {median(data) / 1024:>7.2f} MiB")
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    for name, error in failures.items():
        print(f"FAILED {name}: {error}", file=sys.stderr)
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
