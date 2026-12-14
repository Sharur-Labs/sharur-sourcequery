# Installing Sourcequery v0.1

## Linux binary

Download the archive and its matching checksum from the same GitHub release.
The x86-64 build targets Linux with glibc 2.38 or newer, a compatible
libstdc++ (GLIBCXX_3.4.32), libgcc and SQLite 3 (`libsqlite3.so.0`).
Verify and unpack the files in the same directory.

```sh
sha256sum -c sourcequery-v0.1-linux-x86_64.tar.gz.sha256
tar -xzf sourcequery-v0.1-linux-x86_64.tar.gz
cd sourcequery-v0.1-linux-x86_64
build/sourcequery --version
build/sourcequery examples/forwarding < examples/forwarding/tour.sql
```

Run `build/sourcequery PATH` to open a source directory. The executable
can be copied to a directory on your PATH. It embeds the language parsers
and does not require a Python interpreter. The release archive includes
the [query guide](querying.md), example queries and upstream notices.
Development instructions and links to source files in the README refer
to the source checkout.

## Build from source

On Debian or Ubuntu, install `build-essential`, `libsqlite3-dev`, `curl`,
`ca-certificates`, `coreutils` and `tar`. Run `make` in the checkout. The
first build downloads and verifies the pinned Tree-sitter sources. Run
`make tests` to build the GoogleTest suites, then `utils/run_unit.sh` and
`utils/run_smoke.sh` to run them.

To prepare a Linux package from a clean checkout after testing, run
`utils/package_release.sh`. The script creates a fresh build of the committed revision, runs an
example from the staged package and writes a tarball and checksum in
`build/`. The binary uses the host's C++ runtime, glibc and SQLite.
Packaging needs Git and network access for the pinned grammar sources.
Use an absolute path for a custom `SQLITE_DIR`. The archive's `REVISION`
file records the exact Git commit used to build it.
