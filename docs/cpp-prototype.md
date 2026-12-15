# Legacy C++ options

The legacy C++ code includes a directory walker and a formatter for **SCF records** describing
a function, its location and the symbols it uses. The CLI parses options for both
modes. Generating SCF records from source code and running a server are planned.

## SCF output

SCF records are defined by `Scf` in [`scf.hpp`](../scf.hpp):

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

- `o_create_scf(dirs)` is intended to build the `Scf` records for the files found in the input directory.
- `format_scf(record)` returns the text representation of a record.

Given a record and a path, `write_output_file` in `utils.cpp` can append the
formatted record to a file.

## C++ prototype usage

These commands print the selected configuration. SCF mode also walks the
directory. Neither mode currently writes records or opens a network socket.

```sh
build/sourcequery --host 127.0.0.1               # print default server settings
build/sourcequery --host 0.0.0.0 --port 9000     # server mode on a chosen address
build/sourcequery -d src/ -o project.scf -r 3    # SCF mode
```

Put a legacy flag first to select this parser. Giving `-d` or `-o` selects
SCF mode. Use `--host` or `--port` for server settings. Without arguments
the binary opens the [query shell](querying.md) in the current directory.

### Server mode

| Option | Default | Description |
|---|---|---|
| `-h`, `--host <host>` | `127.0.0.1` | Address to listen on |
| `-p`, `--port <port>` | `8000` | Port to listen on |

A leading `-h ADDRESS` sets the host. Use `--help` or a standalone `-h` for
the query CLI. A leading `-p NUMBER` sets the port, while `-p NAME=VALUE`
binds a named query parameter.

### SCF mode

| Option | Default | Description |
|---|---|---|
| `-d`, `--input-dir <dir>` | `.` | Source directory to analyse |
| `-o`, `--output-path <path>` | `(unset)` | Proposed output file |
| `-r`, `--recurse-depth <n>` | `0` | Planned call depth from `main` (0 means unlimited) |

Host and port options can't be combined with SCF mode options. Unknown
arguments, and options given without a value, are rejected. Errors are printed
as `Error: <message>` and the program exits with status 1.

## Building

Use a C++17 compiler, a C11 compiler, GNU make and the SQLite and libedit
development packages (`libsqlite3-dev` and `libedit-dev` on Debian and Ubuntu).
For a local SQLite installation, set `SQLITE_DIR` to a directory containing
the header and library.

`make native-deps` builds the Tree-sitter runtime and generated C parsers
for all eight grammars. The first build fetches pinned sources, verifies the
SHA-256 digests in `utils/grammars.lock` and compiles them under `build/`.
The unit tests check grammar compatibility and link to SQLite.

Install `curl`, `sha256sum` and `tar` to fetch these sources. The first test build also downloads GoogleTest
1.17.0 into `build/` and checks it against a pinned SHA-256.

| Command | Builds |
|---|---|
| `make` | the program, `build/sourcequery` |
| `make unit` | the unit tests, `build/tests/unit/args_test`, `build/tests/unit/utils_test` and `build/tests/unit/native_test` |
| `make smoke` | the smoke tests, `build/tests/smoke/smoke_test` (and the program, which they run) |
| `make tests` | all of the tests |
| `make all` | the program and all of the tests |

Set `CXX` to choose the compiler, e.g. `make CXX=clang++`. Everything is built
under `build/`; delete it to start from scratch.

## Testing and CI

Each C++ CI workflow has a script in `utils/` that runs the same steps locally:

| Script | CI workflow | What it does |
|---|---|---|
| `utils/run_build.sh` | Build (`build.yml`) | Builds the program with `g++` and with `clang++` |
| `utils/run_unit.sh` | Unit tests (`unit.yml`) | Builds and runs the unit tests |
| `utils/run_smoke.sh` | Smoke tests (`smoke.yml`) | Builds the program and runs the smoke tests against it |
| `utils/run_lint.sh` | Lint (`lint.yml`) | Runs `clang-tidy` with the rules in `.clang-tidy` |

- **Unit tests** (`tests/unit/`) cover CLI options, file handling, parsing,
  value tracking, SQL execution and tree rendering. The unit workflow also
  runs the synthetic navigation and reload benchmarks.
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

## C++ project layout

```
.
├── main.cpp            dispatches to the query shell or legacy parser
├── native/             parsers, value tracing, SQL engine and shell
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

## Legacy mode status

- **Argument parsing:** implemented for both modes.
- **Server mode:** prints the address it would listen on; no server yet.
- **SCF mode:** walks the input directory, keeping paths relative to the
  root and skipping symlinks. The formatter and append helper work with
  supplied records. The CLI does not yet extract records or write a file.
