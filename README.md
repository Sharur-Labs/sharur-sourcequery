# Sharur Sourcequery

Sharur Sourcequery is a tool for querying source code, built to support
vulnerability research, code tracing, and similar analysis. It walks a source
tree and describes each function as an **SCF record**: where the function is
defined, its definition, and the symbols it uses (for example `malloc()`,
`new()` and `delete()`). Records are collected by following calls outward from
`main`, so the output covers the code reachable from the program's entry point.

> **Status: early development.** Argument parsing is in place. Generating and
> formatting SCF records, and the server, are not implemented yet; see
> [Project status](#project-status).

## SCF output

SCF records are defined by `Scf` in [`scf.hpp`](scf.hpp):

| Field | Type | Meaning |
|---|---|---|
| `filename` | `std::string_view` | File that contains the function |
| `line_no` | `long` | Line where the function definition (`fn_def`) starts |
| `fn_def` | `std::string_view` | The function definition, e.g. `int main()` |
| `symbols` | `std::vector<std::string_view>` | Internal symbols used within the function definition |

The example record from `scf.hpp`:

```
{
  filename: main.cpp,
  line_no: 2,
  fn_def: int main(),
  symbols: malloc(), new(), delete()
}
```

`scf.hpp` declares two functions for producing this output:

- `o_create_scf(dirs)` builds the `Scf` records for the files found in the input directory.
- `format_scf(record)` turns one record into the text written to the `.scf` file.

`write_output_file` (in `utils.cpp`) appends each formatted record to the output
file, so an `.scf` file is a sequence of records like the one above.

## Usage

```sh
build/sourcequery                                # server mode on 127.0.0.1:8000
build/sourcequery --host 0.0.0.0 --port 9000     # server mode on a chosen address
build/sourcequery -d src/ -o project.scf -r 3    # SCF mode
```

The program runs in one of two modes. Giving `-d` or `-o` selects SCF mode;
otherwise it runs in server mode.

### Server mode

| Option | Default | Description |
|---|---|---|
| `-h`, `--host <host>` | `127.0.0.1` | Address to listen on |
| `-p`, `--port <port>` | `8000` | Port to listen on |

`-h` means `--host`, not help.

### SCF mode

| Option | Default | Description |
|---|---|---|
| `-d`, `--input-dir <dir>` | `.` | Source directory to analyse |
| `-o`, `--output-path <path>` | not set yet; intended to be `current_working_dir.scf` | File the SCF records are written to |
| `-r`, `--recurse-depth <n>` | `0` | How many levels of calls to follow from `main`; `0` means no limit |

Host and port options can't be combined with SCF mode options. Unknown
arguments, and options given without a value, are rejected. Errors are printed
as `Error: <message>` and the program exits with status 1.

## Building

You need a C++17 compiler (GCC or Clang) and GNU make. Building the tests also
needs `curl`, `sha256sum` and `tar`: the first test build downloads GoogleTest
1.17.0 into `build/` and checks it against a pinned SHA-256.

| Command | Builds |
|---|---|
| `make` | the program, `build/sourcequery` |
| `make unit` | the unit tests, `build/tests/unit/args_test` and `build/tests/unit/utils_test` |
| `make smoke` | the smoke tests, `build/tests/smoke/smoke_test` (and the program, which they run) |
| `make tests` | all of the tests |
| `make all` | the program and all of the tests |

Set `CXX` to choose the compiler, e.g. `make CXX=clang++`. Everything is built
under `build/`; delete it to start from scratch.

## Testing and CI

Each CI workflow has a script in `utils/` that runs the same steps locally:

| Script | CI workflow | What it does |
|---|---|---|
| `utils/run_build.sh` | Build (`build.yml`) | Builds the program with `g++` and with `clang++` |
| `utils/run_unit.sh` | Unit tests (`unit.yml`) | Builds and runs the unit tests |
| `utils/run_smoke.sh` | Smoke tests (`smoke.yml`) | Builds the program and runs the smoke tests against it |
| `utils/run_lint.sh` | Lint (`lint.yml`) | Runs `clang-tidy` with the rules in `.clang-tidy` |

- **Unit tests** (`tests/unit/`) test `parse_args`, `walk_dir` and
  `write_output_file` directly.
- **Smoke tests** (`tests/smoke/`) run the real `build/sourcequery` binary
  with basic arguments and check its exit status and output.
- **Lint** uses the check groups common to C++ projects (`bugprone`, `cert`,
  `clang-analyzer`, `cppcoreguidelines`, `misc`, `modernize`, `performance`,
  `readability` and others) plus compiler warnings. Every finding fails the
  lint. `.clang-tidy` lists the checks that are turned off, with the reason for
  each. CI uses clang-tidy 18; run `CLANG_TIDY=clang-tidy-18 utils/run_lint.sh`
  to match it exactly.

The build, unit and smoke workflows run on pushes to `main` and on pull
requests into `main` or `develop`. Lint runs on every push to any branch.

## Project layout

```
.
├── main.cpp            entry point; selects server or SCF mode
├── args.hpp/.cpp       command-line parsing (ServerMode, ScfMode)
├── scf.hpp/.cpp        the Scf record and functions to create and format it
├── utils.hpp/.cpp      directory walking and writing .scf files
├── makefile            build targets for the program and the tests
├── tests/
│   ├── unit/           GoogleTest unit tests
│   └── smoke/          GoogleTest smoke tests that run the built program
├── utils/              scripts that run each CI check locally
├── .clang-tidy         lint rules
└── .github/workflows/  CI: build, unit, smoke, lint
```

## Project status

- **Argument parsing:** implemented for both modes.
- **Server mode:** prints the address it would listen on; no server yet.
- **SCF mode:** walks the input directory. `o_create_scf` and `format_scf` are
  declared in `scf.hpp` but not written yet (`scf.cpp` is empty), so the program
  doesn't link: `make`, `make smoke` and `make all` fail until `format_scf` has
  a definition. `make unit` works, because the unit tests supply their own
  stand-in `format_scf`.
