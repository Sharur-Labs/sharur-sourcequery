# Desktop repository scale benchmark

Build from the repository root with the same compiler and Qt 6 Widgets
dependencies as the desktop application. The benchmark links the production
window, repository explorer, graph and native index.

```sh
make -f makefile -f benchmarks/desktop_scale.mk -j2 desktop-scale
build/benchmarks/desktop_scale 1000
build/benchmarks/desktop_scale 25000
build/benchmarks/desktop_scale 100000
build/benchmarks/desktop_scale 25000 --cache
```

The runner defaults to Qt's `offscreen` platform. It accepts 3 to 100,000
files, creates an isolated fixture under `TMPDIR` (or the system temporary
directory), and removes it at exit. The fixture cycles through small C++,
JavaScript and Python modules with uniquely named functions and local calls,
plus two JavaScript files for the navigation check. Modules are sharded into
directories of up to 250 files. For *N* files, the SQL snapshot must contain
*2N* functions, *N* calls and *N* arguments. The repository must show the same
file and function counts with no index warnings.

The runner expands the actual repository tree and selects the `pivot`
definition. It verifies an incoming cross-file call from `entry`, a resolved
outgoing call to `prepare`, and the source preview highlight. It replaces
`prepare` with `publish` at the call site, a same-length edit that preserves
all counts and the selected definition's coordinates, and clicks the window's
Reload control. The selection must stay visible and the graph and preview
must show the updated call. With `--cache`, the first open populates an empty
isolated parsed-source cache. The reload uses that cache, then a fresh
window and backend in the same process reopen the edited tree using the
same cache directory. The runner verifies that the cache holds a record for
each source file and the reopened selection shows `publish`.

The output records wall-clock milliseconds and a cumulative process RSS
high-water mark in MiB.

| Milestone | Measured interval |
| --- | --- |
| `generate` | Writing the source fixture |
| `backend_index` | The backend's index call on the window worker, including discovery, source digests, parsing or cache access, call resolution and SQL snapshot construction |
| `workspace_ready` | From open or Reload to index completion in the UI, including repository model and selector population |
| `selection_to_graph` | From expanding and selecting the definition to observable graph cards and highlighted preview |
| `reload_to_graph` | From Reload to the restored selection, updated graph cards and highlighted preview |

The backend row reports RSS sampled at UI readiness. The process peak
includes Qt and native allocations and carries forward from earlier phases,
including across the cached reopen. Fixture creation precedes indexing and
warms the filesystem page cache. The default scenario disables the
application's parsed-source cache. Neither scenario controls OS cache state.
Cached reopen measures a fresh backend and SQL snapshot inside the existing
Qt process. The runner checks cache records and visible results without
counting parser cache hits. Offscreen widgets exercise real UI code, while
these timings exclude a desktop compositor and human input. The small,
repeated modules and single graph neighborhood emphasize file and index
cardinality. Syntax, call density and fan-in in real repositories vary.

On a 4 KiB-block volume, reserve about 500 MiB and 101,000 inodes for the
100,000-file run. A 100,000-file cache run can use about twice that. To set
hard limits on Linux, run inside a dedicated temporary directory so the
fixture is cleaned up even if the process is terminated.

```sh
scratch=$(mktemp -d) || exit
trap 'rm -rf -- "$scratch"' EXIT
(
  ulimit -v 4194304
  TMPDIR="$scratch" timeout --kill-after=5s 240s build/benchmarks/desktop_scale 100000
)
```
