# Installing Sourcequery v0.2

## Linux binary

Download the archive and its matching checksum from the same GitHub release.
The x86-64 build targets Linux with glibc 2.38 or newer, a compatible
libstdc++ (GLIBCXX_3.4.32), libgcc, SQLite 3 (`libsqlite3.so.0`) and libedit
(`libedit.so.2`, provided by `libedit2` on Debian and Ubuntu).
Verify and unpack the files in the same directory.

```sh
sha256sum -c sourcequery-v0.2-linux-x86_64.tar.gz.sha256
tar -xzf sourcequery-v0.2-linux-x86_64.tar.gz
cd sourcequery-v0.2-linux-x86_64
sudo ./install.sh
sq --version
sq examples/forwarding < examples/forwarding/tour.sql
```

The default install puts `sq` in `/usr/local/bin`. Run `./install.sh --user`
to install in `$HOME/.local/bin` without `sudo`, or `./install.sh --prefix DIR`
to use an absolute prefix of your choice. Put the corresponding `bin`
directory on your PATH. If another application provides `sq`, put your
chosen directory first or run Sourcequery by its absolute path. The
installer preserves an existing unrelated command at the destination.
To upgrade an installed copy, run the new release's installer with the
same options.

Run `sq PATH` from any working directory or use `sq` to open the current
directory. The executable embeds the language parsers and requires no
Python interpreter. The release archive includes the [query guide](querying.md),
example queries and upstream notices. Development instructions and links
to source files in the README refer to the source checkout.

## Build from source

Build with a C compiler, a C++17 compiler, GNU make, SQLite and libedit development
headers and libraries, `curl`, `sha256sum` and `tar`. On Debian or Ubuntu,
install `build-essential`, `libsqlite3-dev`, `libedit-dev`, `curl`, `ca-certificates`,
`coreutils` and `tar`. The first build downloads and verifies the pinned
Tree-sitter sources. Run
`make tests` to build the GoogleTest suites, then `utils/run_unit.sh` and
`utils/run_smoke.sh` to run them.

```sh
make
sudo make install
sq --version
```

Use `make install PREFIX="$HOME/.local"` for a per-user install. Package
maintainers can stage with `make install PREFIX=/usr DESTDIR=/absolute/staging/path`.
The `make` build itself creates `build/sourcequery` for direct use.

To prepare a Linux package from a clean checkout after testing, run
`utils/package_release.sh`. The script builds the committed revision from a clean
source archive, installs to a temporary staging directory, runs an example
through `sq` and writes the tarball and checksum in
`build/`. The binary uses the host's C++ runtime, glibc, SQLite and BSD-licensed libedit.
Packaging needs Git and network access for the pinned grammar sources.
Use absolute paths in custom `SQLITE_DIR`, `EDITLINE_CPPFLAGS` and
`EDITLINE_LIBS` values. The archive's `REVISION`
file records the exact Git commit used to build it.
