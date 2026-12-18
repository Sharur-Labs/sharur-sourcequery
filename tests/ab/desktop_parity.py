#!/usr/bin/env python3
"""Compare a v0.2 CLI and a candidate CLI, with optional Qt window parity.

Build the candidate's Qt tests with `make gui-test`, then pass its
`build/tests/gui/window_test` as `--window-test`. The Qt suite will use the
v0.2 CLI as its external reference. The CLI checks require only Python 3.
"""

import argparse
import difflib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
PACKS = {
    "greetings/ci.sql": (8, (8, 0, 8, 8), set()),
    "greetings/navigation.sql": (8, (16, 8, 8, 1), set()),
    "greetings/tour.sql": (8, (8, 8, 8, 5), set()),
    "forwarding/tour.sql": (4, (2, 2, 1, 2, 1), set()),
    "input-greeting/tour.sql": (2, (3, 3, 3), set()),
    "lifecycle/tour.sql": (3, (12, 15, 16), {"caption-return"}),
    "java/tour.sql": (2, (3, 1, 1, 1, 3), set()),
    "csharp/tour.sql": (2, (2, 1, 1, 1, 1), set()),
    "rails/tour.sql": (2, (3, 1, 1, 2, 1, 1, 1), set()),
}


def run(executable, arguments, *, env=None):
    return subprocess.run(
        [str(executable), *map(str, arguments)], cwd=ROOT, env=env,
        capture_output=True, text=True, encoding="utf-8", timeout=60,
    )


def require(condition, message):
    if not condition:
        raise ValueError(message)


def compare(baseline, candidate, arguments, *, exit_code=0):
    before = run(baseline, arguments)
    after = run(candidate, arguments)
    require(before.returncode == exit_code,
            f"Baseline returned {before.returncode} for {arguments}: {before.stderr}{before.stdout}")
    require(after.returncode == before.returncode,
            f"Candidate returned {after.returncode} for {arguments}: {after.stderr}{after.stdout}")
    for channel in ("stdout", "stderr"):
        old, new = getattr(before, channel), getattr(after, channel)
        # The Rails tour filters to format_message. Both calls now return
        # to the matching compose invocation, which forwards to render.
        if channel == "stdout" and Path("examples/rails/tour.sql") in arguments and "--format" in arguments:
            require(new.count("[returned]") == 2, "Expected both formatter returns")
            old = old.replace("[terminal]", "[returned]")
        if old != new:
            diff = "".join(difflib.unified_diff(
                old.splitlines(keepends=True), new.splitlines(keepends=True),
                fromfile=f"v0.2 {channel}", tofile=f"candidate {channel}", n=2,
            ))
            raise ValueError(f"Output differs for {arguments}\n{diff}")
    return after.stdout


def check_pack(compare_cli, project, options, files, rows, labels=()):
    arguments = [project, *options, "--jobs", "2", "--strict"]
    output = compare_cli([*arguments, "--status-json"])
    coverage, *queries = map(json.loads, output.splitlines())
    require(coverage["complete"] and coverage["indexed_files"] == files,
            f"Unexpected coverage: {coverage}")
    require(tuple(query["rows"] for query in queries) == rows
            and all(query["status"] == "ok" for query in queries),
            f"Unexpected query results: {queries}")
    rules = {label["rule"] for query in queries for label in query.get("labels", [])}
    require(set(labels) <= rules, f"Missing expected labels: {set(labels) - rules}")
    for layout in ("classic", "tree"):
        compare_cli([*arguments, "--format", layout])


def check_agenda(baseline, candidate):
    """The returned caption now reaches makeCard. Check that exact delta."""
    pack = ROOT / "examples/agenda/tour.sql"
    args = [pack.parent, "--pack", pack, "--strict", "--jobs", "2"]

    def records(executable):
        result = run(executable, [*args, "--status-json"])
        require(result.returncode == 0, result.stderr)
        return list(map(json.loads, result.stdout.splitlines()))

    before, after = records(baseline), records(candidate)
    require([q["rows"] for q in after[1:]] == [1, 1, 2, 1, 3, 13], str(after))
    require(after[0]["complete"] and after[0]["indexed_files"] == 3, str(after[0]))
    trace = after[5]
    require(trace["id"] == "title-handoffs" and trace["status"] == "ok", str(trace))
    require([(label["rule"], label["row"]) for label in trace["labels"]] ==
            [("agenda-title-input", 1), ("caption-handoff", 2),
             ("caption-sequence", 2), ("agenda-title-input", 3)], str(trace))
    if before[5]["rows"] == 2:
        before[5]["rows"] = 3
        before[5]["labels"].append(dict(before[5]["labels"][0], row=3, line=6, column=12))
    require(before == after, f"Unexpected agenda differences: {before} vs {after}")
    for layout in ("classic", "tree"):
        options = [*args, "--format", layout]
        old, new = (run(exe, options) for exe in (baseline, candidate))
        require(old.returncode == new.returncode == 0 and old.stderr == new.stderr, new.stderr)
        prefix, trace = new.stdout.split("== Query 5 ", 1)
        trace, suffix = trace.split("== Query 6 ", 1)
        require(old.stdout.startswith(prefix) and old.stdout.endswith(suffix), new.stdout)
        require("makeCard(label)" in trace and "[returned]" in trace and
                "caption-sequence" in trace and "Status: ok (3 rows)" in trace, trace)
    print("PASS  agenda preserves the first two hops and follows the return into makeCard")


def check_methods(compare_cli):
    with tempfile.TemporaryDirectory(prefix="sourcequery-methods-") as directory:
        project = Path(directory)
        (project / "Presentation.java").write_text(
            "final class Presentation {\n"
            "  void greet(String name) {\n"
            "    this.reset();\n"
            "    this.display(name);\n"
            "  }\n"
            "  void reset() {}\n"
            "  void display(String text) {}\n"
            "}\n", encoding="utf-8",
        )
        (project / "size.cpp").write_text(
            "void show(const std::string &name) { draw(name.size()); }\n", encoding="utf-8",
        )
        args = ["-q", "CALLS FROM 'greet'", "-q", "TRACE PARAMETER 'name' IN 'greet'",
                "-q", "TRACE PARAMETER 'name' IN 'show'", "-q", "LOCATE 'name'"]
        check_pack(compare_cli, project, args, 2, (2, 1, 0, 2))
        trace = compare_cli([project, "-q", args[3], "--format", "classic"])
        require("this.display" in trace and "display(text)" in trace and "this.reset" not in trace,
                "Only the method with an explicit forwarded argument should be a TRACE hop")
        print("PASS  method calls, argument forwarding and receiver-only reads")


def check_synthetic(compare_cli):
    with tempfile.TemporaryDirectory(prefix="sourcequery-ab-") as directory:
        project = Path(directory)
        depth = 80
        chain = [f"function hop{i}(value) {{ hop{i + 1}(value); }}" for i in range(depth - 1)]
        chain.append(f"function hop{depth - 1}(value) {{ hop40(value); }}")
        (project / "chain.js").write_text("\n".join(chain), encoding="utf-8")
        (project / "large.js").write_text(
            ("// " + "x" * 1024 + "\n") * 4200
            + "function large(name) { printName(name); }\n",
            encoding="utf-8",
        )
        trace = "TRACE PARAMETER 'value' IN 'hop0' FILE 'chain.js'"
        args = ["-q", trace, "-q", "DEFINITIONS 'large'", "-q", "LOCATE 'large.js' LINE 4201"]
        check_pack(compare_cli, project, args, 2, (depth, 1, 1))
        classic = compare_cli([project, "-q", trace, "--format", "classic"])
        require(f"Hop {depth} " in classic and "[cycle]" in classic,
                f"Expected the {depth}-hop trace to end in a cycle")
        print(f"PASS  {depth}-hop cyclic trace and >4 MiB source definition/call")

        failed = compare_cli([project, "-q", "SELECT * FROM missing_table", "-q", "SELECT 42",
                              "--jobs", "2", "--strict", "--status-json"], exit_code=1)
        _, error, success = map(json.loads, failed.splitlines())
        require(error["status"] == "error" and success["status"] == "ok",
                "Expected the strict pack to report an error and keep its later result")
        print("PASS  strict pack diagnostics and continuation")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path, help="v0.2 CLI executable")
    parser.add_argument("candidate", type=Path, help="candidate CLI executable")
    parser.add_argument("--window-test", type=Path, help="candidate Qt window_test executable")
    args = parser.parse_args()
    baseline, candidate = args.baseline.resolve(), args.candidate.resolve()

    def compare_cli(arguments, *, exit_code=0):
        return compare(baseline, candidate, arguments, exit_code=exit_code)

    try:
        require(not baseline.samefile(candidate), "Pass two independent CLI executables")
        for pack, (files, rows, labels) in PACKS.items():
            path = Path("examples") / pack
            check_pack(compare_cli, path.parent, ["--pack", path], files, rows, labels)
            print(f"PASS  {path} ({files} source files, {len(rows)} queries)")
        check_agenda(baseline, candidate)
        check_methods(compare_cli)
        check_synthetic(compare_cli)
        if args.window_test:
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
            window = run(args.window_test.resolve(), [baseline], env=env)
            require(window.returncode == 0, window.stdout + window.stderr)
            print(window.stdout, end="")
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"A/B parity failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
