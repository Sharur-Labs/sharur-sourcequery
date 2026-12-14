# Synthetic repository-scale benchmark

Run the native pipeline on a reproducible fixture without executing the generated
source. The runner takes a directory that does not yet exist and the total number
of supported files to generate. It leaves the directory in place so another tool
can inspect the same source. Choose a volume with enough space and inodes for your
tier.

```sh
work=$(mktemp -d)
utils/run_scale_benchmark.sh "$work/pilot" 1000
utils/run_scale_benchmark.sh "$work/25k" 25000
utils/run_scale_benchmark.sh "$work/100k" 100000
utils/run_scale_benchmark.sh "$work/350k" 350000
```

Run the tiers you need. All tiers use the same generator and differ only in
file count. Each group of twenty modules contains twelve C++ headers, six C++
implementation files, one JavaScript module and one Python module. There is
also one shared JavaScript file. The file count includes that shared file.
Modules are sharded into directories of up to 512 files. The headers contain
member declarations and enums. The implementation and script files contain
small functions with assignments, branches, loops and explicit calls. This
targets roughly 45 million source lines at 350,000 files without comment
padding. The fixture approximates corpus size and a mixed source density, with
repeated templates for reproducibility.

| Files | Generated source lines |
| ---: | ---: |
| 1,000 | 130,025 |
| 25,000 | 3,253,625 |
| 100,000 | 13,014,875 |
| 350,000 | 45,552,375 |

The runner prints counts per language or file kind, total source bytes and
lines, and indexed file, function, call and argument counts. It measures
generation, discovery and parsing, SQL index construction, and both queries
separately. Peak RSS is cumulative for the benchmark process on Linux or
macOS. Build time occurs before these measurements. The exact spelling query
must count one `publish` call per generated JavaScript module. The cross-file
trace must follow `preview(name)` in `part0/unit0.js` to `publish(label)` in
`banner.js` and reach the `display` call at hop two. The runner fails if any
fixture file is skipped, any parse reports an error, or the indexed file,
function, call or argument totals differ from the expectations for the generated
mix. Both the exact spelling and cross-file queries must also match their
expected results.

Use `SQLITE_DIR` for a custom SQLite installation or `SCALE_BUILD_DIR` to put
the native build outside the checkout. This workload measures the generated
corpus. Real repository cost also depends on syntax, linking and call density,
file layout, cache state and hardware.

The 1,000-file pilot indexed 2,051 functions, 3,551 calls and 5,051 arguments.
It found the expected 50 exact `publish` calls and passed the cross-file check.
It took 0.86 seconds overall and peaked at 15.8 MiB RSS on the pilot machine.
Simple linear scaling of that elapsed time gives about 21, 86 and 301 seconds
for the three larger tiers. Measure each tier to establish its actual time and
memory, since the pilot alone cannot establish how they scale.
