# Installing Sourcequery v0.4

## Linux binary

Download the archive and its matching checksum from the same GitHub release.
The x86-64 release targets Linux with glibc. For dynamically linked builds,
check the archive's `GLIBC_MINIMUM` against the version printed by
`getconf GNU_LIBC_VERSION`.
The CLI includes
SQLite, libedit, its terminal support libraries and the GCC C++ runtime.
You can install offline without installing those libraries on the host.
The installer uses Bash and GNU coreutils.
Verify and unpack the files in the same directory.

```sh
sha256sum -c sourcequery-v0.4-linux-x86_64.tar.gz.sha256
tar -xzf sourcequery-v0.4-linux-x86_64.tar.gz
cd sourcequery-v0.4-linux-x86_64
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
same options. The installer runs the staged binary with `--version` before
replacing the previous executable. If an older installation reports a missing
`libedit.so.2` or `libsqlite3.so.0`, install the new archive over it using the
original prefix. Use `command -v sq` to check which copy your shell finds.

Run `sq PATH` from any working directory or use `sq` to open the current
directory. The executable embeds the language parsers and requires no
Python interpreter. The release archive includes the [query guide](querying.md),
example queries and upstream notices. Development instructions and links
to source files in the README refer to the source checkout.

## Build from source

Build with a C compiler, a C++17 compiler, GNU make, SQLite and libedit development
headers and libraries, `curl`, `sha256sum` and `tar`. On Debian or Ubuntu,
install `build-essential`, `libsqlite3-dev`, `libedit-dev`, `libncurses-dev`,
`libbsd-dev`, `libmd-dev`, `curl`, `ca-certificates`, `coreutils` and `tar`.
Use a libedit release that provides `el_replacestr`, such as the version in
Debian 12 or Ubuntu 24.04. The first build downloads and verifies the pinned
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
The `make` build creates `build/sourcequery` for development with shared
libraries. On Linux, `make install` links a separate `build/portable/sourcequery`
with static application dependencies. Use `make install PORTABLE=0` to install
the development binary on systems that provide the matching shared libraries.

## Packaging a Linux release

On Debian or Ubuntu, run the tests and then use
`utils/package_release.sh`. The script builds the committed revision from a clean
source archive, installs to a temporary staging directory, runs an example
through `sq` and writes the tarball and checksum in
`build/`. Packaging needs Git, binutils, the static archives provided by the
development packages above, their copyright notices under `/usr/share/doc`
and network access for the pinned grammar sources. The script checks the
ELF dependencies and includes the library notices in `licenses/`. Build on
the oldest glibc version you want to support. The archive's `REVISION` file
records the exact Git commit used to build it.
