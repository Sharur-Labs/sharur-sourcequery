#!/usr/bin/env python3
r"""Compare Sourcequery binaries on a deterministic code-navigation corpus.

Example:
    python3 utils/benchmark_v02.py --baseline /tmp/sq-v01 --baseline-checkout /path/to/v01 \
        --candidate /tmp/sq-v02 --candidate-checkout /path/to/v02 --release-checks

Fresh index measurements start before launching the process. For the other
workloads, the shell signals that its index is ready and only then receives
the benchmark commands. Each workload has its own process and peak RSS.
The benchmark requires Linux wait4 for per-process RSS in KiB. It does not
clear filesystem caches, and it alternates binary order to limit cache bias.
The mixed-language fixture has at most 16 call hops. The v0.1 benchmark
uses TRACE with DEPTH 16 and the v0.2 benchmark uses bare TRACE.
"""

import argparse
import difflib
import hashlib
from itertools import islice
import json
import os
from pathlib import Path
import re
import select
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory, TemporaryFile
from threading import Thread
from time import perf_counter, sleep
from typing import NamedTuple


STEPS = 16
DIALECTS = (
    ("py", "python"),
    ("js", "javascript"),
    ("ts", "typescript"),
    ("tsx", "tsx"),
    ("c", "c"),
    ("cpp", "cpp"),
    ("rs", "rust"),
    ("go", "go"),
)
READY = b"sq_benchmark_ready"
DONE = b"sq_benchmark_done"


class Sample(NamedTuple):
    seconds: float
    peak_rss_kib: int
    output: str


def function_name(extension, group, step):
    return f"step_{extension}_{group:04}_{step:02}"


def module(extension, group):
    """A chain of forwarding functions, each also calling a local recorder."""
    recorder = function_name(extension, group, STEPS)
    head = "package catalog\n\n" if extension == "go" else ""
    functions = []
    for step in reversed(range(STEPS + 1)):
        name = function_name(extension, group, step)
        following = function_name(extension, group, step + 1)
        parameters = "payload, offset" if step < STEPS else "payload"
        successor = f"{following}(label, offset)" if step < STEPS else ""
        if step == STEPS - 1:
            successor = "label"
        if extension == "py":
            body = (
                f"    label = payload\n    {recorder}(label)\n    return {successor}"
                if successor else "    return payload"
            )
            functions.append(f"def {name}({parameters}):\n{body}\n")
            continue

        if extension in {"ts", "tsx"}:
            parameters = "payload: string, offset: number" if successor else "payload: string"
        if extension in {"c", "cpp", "rs", "go"}:
            parameters = {
                "c": "int payload, int offset" if successor else "int payload",
                "cpp": "int payload, int offset" if successor else "int payload",
                "rs": "payload: i32, offset: i32" if successor else "payload: i32",
                "go": "payload, offset int" if successor else "payload int",
            }[extension]
        declaration, assignment, end = {
            "js": (f"function {name}({parameters})", "const label = payload;", ";"),
            "ts": (f"function {name}({parameters})", "const label = payload;", ";"),
            "tsx": (f"function {name}({parameters})", "const label = payload;", ";"),
            "c": (f"int {name}({parameters})", "int label = payload;", ";"),
            "cpp": (f"int {name}({parameters})", "const int label = payload;", ";"),
            "rs": (f"fn {name}({parameters}) -> i32", "let label = payload;", ";"),
            "go": (f"func {name}({parameters}) int", "label := payload", ""),
        }[extension]
        body = (
            f"    {assignment}\n    {recorder}(label){end}\n    return {successor}{end}"
            if successor else f"    return payload{end}"
        )
        functions.append(f"{declaration} {{\n{body}\n}}\n")

    if extension == "tsx":
        functions.append("export function view(label: string) { return <span>{label}</span>; }\n")
    return head + "\n".join(functions)


def make_corpus(root, groups):
    for group in range(groups):
        package = root / f"catalog_{group:04}"
        package.mkdir(parents=True)
        for extension, _ in DIALECTS:
            source = package / f"render.{extension}"
            source.write_text(module(extension, group), encoding="utf-8")


def marker(value):
    return b"SELECT '" + value + b"' AS benchmark_phase;\n"


def read_through(stream, delimiter, deadline):
    output = bytearray()
    while True:
        left = max(deadline - perf_counter(), 0)
        if not select.select([stream], [], [], left)[0]:
            raise TimeoutError("benchmark process stopped responding")
        chunk = os.read(stream.fileno(), 65_536)
        if not chunk:
            if delimiter is not None:
                raise RuntimeError(f"benchmark process exited before {delimiter.decode().strip()}")
            break
        search_from = max(0, len(output) - len(delimiter) + 1) if delimiter else 0
        output.extend(chunk)
        if delimiter and output.find(delimiter, search_from) != -1:
            break
    return bytes(output)


def wait_child(process, deadline):
    while perf_counter() < deadline:
        pid, status, usage = os.wait4(process.pid, os.WNOHANG)
        if pid:
            process.returncode = os.waitstatus_to_exitcode(status)
            return usage.ru_maxrss
        sleep(0.001)
    raise TimeoutError("benchmark process did not exit")


def measure(binary, root, script, *, warm, timeout):
    with TemporaryFile() as diagnostics:
        start = perf_counter()
        deadline = start + timeout
        process = subprocess.Popen(
            [binary, root],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=diagnostics,
        )
        sender = None
        try:
            if warm:
                process.stdin.write(marker(READY))
                process.stdin.flush()
                read_through(process.stdout, b"\n" + READY + b"\n", deadline)
                start = perf_counter()

            def send_script():
                try:
                    with process.stdin:
                        process.stdin.write(script.encode("utf-8") + marker(DONE) + b".quit\n")
                except BrokenPipeError:
                    # The reader identifies a premature exit and reports its diagnostics.
                    pass

            sender = Thread(target=send_script)
            sender.start()
            output = read_through(process.stdout, b"\n" + DONE + b"\n", deadline)
            elapsed = perf_counter() - start
            remainder = read_through(process.stdout, None, deadline)
            rss = wait_child(process, deadline)
            diagnostics.seek(0)
            errors = diagnostics.read().decode("utf-8", errors="replace")
            if process.returncode or errors or remainder or not output.endswith(b"\n" + DONE + b"\n"):
                raise RuntimeError(f"{binary} exited {process.returncode} with diagnostics: {errors!r}")
        except Exception as error:
            if process.returncode is None:
                process.kill()
                process.wait()
            diagnostics.seek(0)
            errors = diagnostics.read().decode("utf-8", errors="replace")
            raise RuntimeError(f"{binary}: {error}\n{errors}") from error
        finally:
            if sender is not None:
                sender.join()
            else:
                process.stdin.close()
            process.stdout.close()
    return Sample(elapsed, rss, output.decode("utf-8").rsplit("\nbenchmark_phase\n", 1)[0] + "\n")


SQL_BATCH = """\
SELECT files.path, functions.line
FROM functions JOIN files ON files.id = functions.file_id
WHERE functions.name = :entry ORDER BY files.path, functions.line;
SELECT files.path, calls.line, calls.callee
FROM calls JOIN functions ON functions.id = calls.function_id
JOIN files ON files.id = functions.file_id
WHERE calls.callee = :following ORDER BY files.path, calls.line;
SELECT path, function_name, callee, via
FROM flows WHERE function_name = :entry ORDER BY path, call_line, argument_position;
SELECT files.path, calls.callee, target.name AS parameter, argument_links.status
FROM calls JOIN functions ON functions.id = calls.function_id
JOIN files ON files.id = functions.file_id JOIN arguments ON arguments.call_id = calls.id
JOIN argument_links ON argument_links.argument_id = arguments.id
LEFT JOIN parameters AS target ON target.id = argument_links.target_parameter_id
WHERE functions.name = :entry ORDER BY files.path, calls.line, arguments.position;
"""

NAVIGATION_BATCH = """\
.param entry={entry}
.param following={following}
.param file={path}
DEFINITIONS :entry FILE :file;
CALLS TO :following;
CALLS FROM :entry FILE :file;
LOCATE :file LINE {first_line};
{summary};
"""

SHELL_COMMANDS = """\
.schema
.param entry=render
.params
.format classic
.unset entry
.params
.format tree
"""


def workload_scripts(groups, repeats, trace_suffix, summary="OVERVIEW SUMMARY"):
    sql = []
    trace = []
    navigation = []
    for index in range(repeats):
        extension, _ = DIALECTS[index % len(DIALECTS)]
        group = (index * 17 + 3) % groups
        entry = function_name(extension, group, 0)
        following = function_name(extension, group, 1)
        sql.append(f".param entry={entry}\n.param following={following}\n{SQL_BATCH}")
        trace.append(f"TRACE PARAMETER 'payload' IN '{entry}'{trace_suffix};\n")
        navigation.append(NAVIGATION_BATCH.format(
            entry=entry, following=following, path=f"catalog_{group:04}/render.{extension}",
            first_line=3 if extension == "go" else 1, summary=summary,
        ))
    return {
        "cold index": "SELECT count(*) AS total_files, sum(has_errors) AS parse_errors FROM files;\n",
        "warm SQL": "".join(sql),
        "warm TRACE": "".join(trace),
        "warm navigation": "".join(navigation),
        "warm shell": SHELL_COMMANDS * repeats,
    }


def run_cli(binary, arguments, *, script=None):
    result = subprocess.run(
        [binary, *arguments], input=script or "", capture_output=True, text=True,
        encoding="utf-8", timeout=60, check=False,
    )
    if result.returncode or result.stderr:
        raise RuntimeError(f"{binary} exited {result.returncode}: {result.stderr}")
    return result.stdout


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def compare(name, baseline, candidate):
    if baseline != candidate:
        diff = difflib.unified_diff(baseline.splitlines(), candidate.splitlines(), "baseline", "candidate")
        raise RuntimeError(f"{name} output differs:\n" + "\n".join(islice(diff, 40)))


def compare_trace(name, baseline, candidate):
    # Earlier binaries omit source annotations. Keep all original tree lines,
    # raw timings, hashes and within-build repeatability checks intact.
    if re.search(r"^   parameter ", candidate, re.MULTILINE) and not re.search(
        r"^   parameter ", baseline, re.MULTILINE
    ):
        candidate = re.sub(
            r"^[│ ]{3,}(?:(?:parameter|assigned|from) .+ at |argument at )"
            r".+:\d+:\d+(?: → parameter .+ at .+:\d+:\d+)?\n",
            "", candidate, flags=re.MULTILINE,
        )
    compare(name, baseline, candidate)


def compare_workload(name, baseline, candidate):
    if name == "warm TRACE":
        return compare_trace(name, baseline, candidate)
    if name == "warm shell":
        # v0.1.1 added a table to .schema. Compare the common schema with v0.1.
        if "CREATE TABLE parameter_uses (" not in baseline:
            candidate = re.sub(r"CREATE TABLE parameter_uses \(\n[^;]+;\n\n", "", candidate)
        # The v0.2 flows view also constrains the function via the parameter.
        if "JOIN functions ON functions.id = parameters.function_id" not in baseline:
            candidate = candidate.replace(
                "JOIN functions ON functions.id = parameters.function_id\n"
                "              AND functions.id = calls.function_id\n",
                "JOIN functions ON functions.id = calls.function_id\n",
            )
    compare(name, baseline, candidate)


def check_small_corpus(binary, root):
    output = run_cli(binary, [root, "-q", """
        SELECT files.language, count(DISTINCT files.id) AS files, count(functions.id) AS definitions
        FROM files JOIN functions ON functions.file_id = files.id
        GROUP BY files.language ORDER BY files.language;
    """])
    rows = [line.split() for line in output.splitlines()[2:]]
    expected = [[language, "1", str(STEPS + 1 + (extension == "tsx"))] for extension, language in DIALECTS]
    require(sorted(rows) == sorted(expected), f"mixed-language definition counts differ: {rows}")
    help_output = run_cli(binary, [root], script=".help\n.quit\nSELECT 123456789 AS after_quit;\n")
    for command in (".schema", ".format", ".param", ".params", ".unset", ".help", ".quit"):
        require(command in help_output, f"shell .help omits {command}")
    require("after_quit" not in help_output, ".quit did not stop the shell")
    return output


def check_example_queries(binary, checkout, trace_suffix, summary):
    greetings = checkout / "examples" / "greetings"
    forwarding = checkout / "examples" / "forwarding"
    lifecycle = checkout / "examples" / "lifecycle"
    output = run_cli(binary, [greetings, "-q", """
        SELECT count(DISTINCT language) AS languages
        FROM files JOIN functions ON functions.file_id = files.id
        WHERE functions.name = 'greet';
    """])
    require(output.splitlines()[-1].strip() == "8", "expected greet definitions in eight example languages")
    def example_text(name):
        text = (greetings / name).read_text(encoding="utf-8")
        return re.sub(r"^OVERVIEW(?: SUMMARY)?;", summary + ";", text, flags=re.MULTILINE)

    navigation = run_cli(binary, [greetings], script=example_text("navigation.sql"))
    lifecycle_output = run_cli(binary, [
        lifecycle, "-q", "LIFECYCLE FROM 'app.js' LINE 4 COLUMN 25 TO 'board.js' LINE 1 COLUMN 22",
    ])
    with TemporaryDirectory(prefix="sq-pack-") as directory:
        pack = Path(directory) / "ci.sql"
        pack.write_text(example_text("ci.sql"), encoding="utf-8")
        statuses = run_cli(binary, [
            greetings, "--pack", pack, "--jobs", "2", "--strict", "--status-json",
        ]).replace(str(pack), "ci.sql")
    coverage, *queries = [json.loads(line) for line in statuses.splitlines()]
    require(coverage.get("complete") is True, f"incomplete greeting example coverage: {coverage}")
    require(len(queries) == 4 and all(query.get("status") == "ok" for query in queries), f"unexpected query pack status: {queries}")
    return {
        trace_format: run_cli(binary, [
            forwarding, "--format", trace_format,
            "-q", f"TRACE PARAMETER 'name' IN 'greet' FILE 'compose.js'{trace_suffix}",
        ])
        for trace_format in ("tree", "classic")
    } | {"navigation": navigation, "lifecycle": lifecycle_output, "query pack": statuses}


def check_example_tours(binary, checkout):
    for name in ("greetings", "forwarding", "lifecycle"):
        example = checkout / "examples" / name
        tour = example / "tour.sql"
        require(run_cli(binary, [example], script=tour.read_text(encoding="utf-8")), f"{tour} produced no output")


TRACE_DEPTH = 24
TRACE_WIDTH = 1_050
CHAIN_QUERY = "TRACE PARAMETER 'value' IN 'chain_0'"
WIDE_QUERY = "TRACE PARAMETER 'value' IN 'preview'"


def make_uncapped_fixture(root):
    root.mkdir()
    chain = [
        f"function chain_{i}(value) {{ return chain_{i + 1}(value); }}"
        for i in range(TRACE_DEPTH)
    ]
    chain.append(f"function chain_{TRACE_DEPTH}(value) {{ return value; }}")
    (root / "chain.js").write_text("\n".join(chain) + "\n", encoding="utf-8")
    (root / "wide.js").write_text(
        "function stamp(value) { return value; }\n"
        "function preview(value) {\n" + "  stamp(value);\n" * TRACE_WIDTH + "}\n",
        encoding="utf-8",
    )
    (root / "cycle.js").write_text(
        "function greet(value) { return repeat(value); }\n"
        "function repeat(value) { return greet(value); }\n",
        encoding="utf-8",
    )


def check_trace_rejection(binary, root, clause):
    result = subprocess.run(
        [binary, root, "-q", f"{CHAIN_QUERY} {clause}"], capture_output=True,
        text=True, encoding="utf-8", timeout=60, check=False,
    )
    require(
        result.returncode == 1 and not result.stdout and "Expected TRACE PARAMETER" in result.stderr,
        f"{clause} did not produce a TRACE syntax error: exit={result.returncode}, "
        f"stdout={result.stdout[:200]!r}, stderr={result.stderr!r}",
    )


def check_trace_depth(binary, root):
    deep = run_cli(binary, [root, "-q", CHAIN_QUERY])
    require(
        f"chain_{TRACE_DEPTH}(value) ← argument 1: value [terminal]" in deep,
        f"TRACE did not reach the terminal call at hop {TRACE_DEPTH}",
    )


def check_trace_width(binary, root):
    wide = run_cli(binary, [root, "-q", WIDE_QUERY])
    require(
        wide.count("stamp(value) ← argument 1: value [terminal]") == TRACE_WIDTH,
        f"TRACE did not show all {TRACE_WIDTH} calls",
    )


def check_trace_cycle(binary, root):
    cyclic = run_cli(binary, [root, "-q", "TRACE PARAMETER 'value' IN 'greet'"])
    require("[cycle]" in cyclic and cyclic.count("repeat(value)") == 1, "default TRACE did not terminate the cycle")


def trace_suffix(binary):
    version = run_cli(binary, ["--version"]).strip()
    match = re.fullmatch(r"(?:sourcequery|sq) (0\.[12])(?:\.\d+)?", version)
    require(match, f"unrecognized Sourcequery version for {binary}: {version!r}")
    return " DEPTH 16" if match[1] == "0.1" else ""


def positive(value):
    parsed = int(value)
    if parsed < 1:
        raise argparse.ArgumentTypeError("expected an integer greater than 0")
    return parsed


def verify(failures, label, check, *arguments, **options):
    try:
        return check(*arguments, **options)
    except (RuntimeError, OSError, ValueError, subprocess.SubprocessError) as error:
        failures.setdefault(label, str(error))
        return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--baseline-checkout", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--candidate-checkout", type=Path)
    parser.add_argument("--groups", type=positive, default=100, help="groups of eight source files (default: 100)")
    parser.add_argument("--rounds", type=positive, default=5)
    parser.add_argument("--repeats", type=positive, default=32, help="batches per warm workload (default: 32)")
    parser.add_argument("--timeout", type=positive, default=180, help="seconds per benchmark process")
    parser.add_argument("--json", type=Path, help="save per-round timings, RSS and output hashes")
    parser.add_argument("--release-checks", action="store_true", help="check v0.2 TRACE syntax, long paths and wide results")
    args = parser.parse_args()
    if args.release_checks and args.candidate is None:
        parser.error("--release-checks requires --candidate")

    binaries = {"baseline": args.baseline.resolve()}
    if args.candidate is not None:
        binaries["candidate"] = args.candidate.resolve()
    for binary in binaries.values():
        require(os.access(binary, os.X_OK) and binary.is_file(), f"not an executable file: {binary}")

    suffixes = {label: trace_suffix(binary) for label, binary in binaries.items()}
    # v0.1 returned language totals for bare OVERVIEW. Detect the signature
    # listing by capability so older v0.2 snapshots can still serve as baselines.
    summaries = {}
    for label, binary in binaries.items():
        help_text = run_cli(binary, [args.baseline_checkout / "examples/forwarding"], script=".help\n")
        summaries[label] = "OVERVIEW SUMMARY" if "OVERVIEW SUMMARY" in help_text else "OVERVIEW"
    scripts = {label: workload_scripts(args.groups, args.repeats, suffix, summaries[label])
               for label, suffix in suffixes.items()}
    samples = {workload: {label: [] for label in binaries} for workload in scripts["baseline"]}
    reference = {workload: {} for workload in samples}
    failures = {}
    with TemporaryDirectory(prefix="sq-benchmark-") as directory:
        root = Path(directory)
        small = root / "small"
        make_corpus(small, 1)
        mixed_baseline = verify(failures, "baseline mixed-language fixture", check_small_corpus, binaries["baseline"], small)
        baseline_examples = verify(
            failures, "baseline example queries", check_example_queries, binaries["baseline"],
            args.baseline_checkout, suffixes["baseline"], summaries["baseline"],
        )
        verify(failures, "baseline example tours", check_example_tours, binaries["baseline"], args.baseline_checkout)
        if "candidate" in binaries:
            mixed_candidate = verify(failures, "candidate mixed-language fixture", check_small_corpus, binaries["candidate"], small)
            if mixed_baseline is not None and mixed_candidate is not None:
                verify(failures, "mixed-language fixture parity", compare, "mixed-language SQL", mixed_baseline, mixed_candidate)
            candidate_examples = verify(
                failures, "candidate example queries", check_example_queries, binaries["candidate"],
                args.baseline_checkout, suffixes["candidate"], summaries["candidate"],
            )
            if baseline_examples is not None and candidate_examples is not None:
                for name, output in candidate_examples.items():
                    check = compare_trace if name == "tree" else compare
                    verify(failures, f"example queries ({name})", check, name, baseline_examples[name], output)
            if args.candidate_checkout is not None:
                verify(failures, "candidate example tours", check_example_tours, binaries["candidate"], args.candidate_checkout)
        if args.release_checks:
            candidate = binaries["candidate"]
            uncapped = root / "uncapped"
            make_uncapped_fixture(uncapped)
            verify(failures, "TRACE DEPTH rejection", check_trace_rejection, candidate, uncapped, "DEPTH 2")
            verify(failures, "TRACE LIMIT rejection", check_trace_rejection, candidate, uncapped, "LIMIT 1")
            verify(failures, "TRACE depth", check_trace_depth, candidate, uncapped)
            verify(failures, "TRACE width", check_trace_width, candidate, uncapped)
            verify(failures, "TRACE cycles", check_trace_cycle, candidate, uncapped)

        corpus = root / "corpus"
        make_corpus(corpus, args.groups)
        file_count = args.groups * len(DIALECTS)
        print(f"Corpus: {file_count:,} files, {args.groups * (len(DIALECTS) * (STEPS + 1) + 1):,} definitions")
        print(f"{args.rounds} round(s), {args.repeats} batches per warm workload. Filesystem caches are retained.", flush=True)
        for round_number in range(args.rounds):
            order = list(binaries) if round_number % 2 == 0 else list(reversed(binaries))
            for workload in samples:
                for label in order:
                    sample = verify(
                        failures, f"{workload} ({label})", measure, binaries[label], corpus, scripts[label][workload],
                        warm=workload != "cold index", timeout=args.timeout,
                    )
                    if sample is None:
                        continue
                    if workload == "cold index":
                        verify(
                            failures, f"indexed file count ({label})", require,
                            re.search(rf"^\s*{file_count}\s+0\s*$", sample.output, re.MULTILINE),
                            f"unexpected indexed file count or parse errors: {sample.output}",
                        )
                    first = reference[workload].setdefault(label, sample.output)
                    verify(failures, f"{workload} ({label}) repeatability", compare, workload, first, sample.output)
                    samples[workload][label].append(sample)

    data = {"groups": args.groups, "repeats": args.repeats, "rounds": args.rounds, "workloads": {}}
    print(f"{'workload':<16} {'build':<11} {'median ms':>10} {'median peak MiB':>16} {'relative time':>14}")
    for workload, by_build in samples.items():
        outputs = reference[workload]
        if "baseline" in outputs and "candidate" in outputs:
            verify(failures, f"{workload} parity", compare_workload, workload, outputs["baseline"], outputs["candidate"])
        baseline_seconds = median(sample.seconds for sample in by_build["baseline"]) if by_build["baseline"] else None
        data["workloads"][workload] = {"builds": {}}
        for label, measurements in by_build.items():
            if not measurements:
                continue
            seconds = median(sample.seconds for sample in measurements)
            peak = median(sample.peak_rss_kib for sample in measurements) / 1024
            relative = f"{seconds / baseline_seconds:.2%}" if baseline_seconds else "unavailable"
            print(f"{workload:<16} {label:<11} {seconds * 1000:>10.2f} {peak:>16.2f} {relative:>14}")
            data["workloads"][workload]["builds"][label] = {
                "output_sha256": hashlib.sha256(outputs[label].encode("utf-8")).hexdigest(),
                "measurements": [
                    {"seconds": sample.seconds, "peak_rss_kib": sample.peak_rss_kib} for sample in measurements
                ],
            }
    data["failures"] = failures
    if args.json:
        args.json.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
    if failures:
        for name, error in failures.items():
            print(f"FAILED {name}: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
