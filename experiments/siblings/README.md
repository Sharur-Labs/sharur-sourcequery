# Cross-language structural siblings

Use this query to find functions in another language with the same or nearly
the same parameter count and sequence of call arities. It can help you locate
a candidate implementation when a port changed the names.

## Exercise

From the repository root, build Sourcequery and run the query against the
included Python and JavaScript badge fixture.

```sh
make
build/sourcequery experiments/siblings/fixture \
  -q "$(cat experiments/siblings/siblings.sql)" \
  --param origin_path=badge.py --param origin_function=make_label
```

`make_label` has two indexed parameters and calls with one and then two
arguments. Its results are:

| Candidate in `badge.js` | Indexed parameters | Call arities | Shape |
| --- | ---: | --- | --- |
| `buildBadge` at 13:1 | 2 | `1,2` | Exact |
| `clampScore` at 18:1 | 2 | `1,2` | Exact |
| `badgeWithOption` at 23:1 | 3 | `1,2` | Near, one additional parameter |
| `bannerWithMarker` at 28:1 | 2 | `1,3` | Near, one additional argument |

Read `buildBadge` and `clampScore` side by side. The former constructs a badge
like the Python function. The latter rounds and clamps a number. Both have the
same shape. This is a deliberate false positive and a reason to inspect the
code before drawing a conclusion.

Try `--param origin_function=preview_line` for an exact match with the call
arities `0,1`. Try `--param origin_function=marked_label` to find two
`greet` definitions at `badge.js:57:16` and `badge.js:57:104`.
Try `--param origin_function=caption` for an empty result because two methods
share that simple name in `badge.py`.

Run the reproducible fixture checks with:

```sh
experiments/siblings/check.sh
# Or use a specific build.
experiments/siblings/check.sh /path/to/sourcequery
```

The checks assert all rows for the successful queries, including the exact
false positive and the distinct columns for same-line definitions. They also
cover an ambiguous name, one-call and zero-call origins, and a missing name.

## How to read the result

- The path and simple name must identify exactly one origin in a file without
  parse errors. Calls are ordered by source line, column and their index ID.
  Results include 1-based lines and UTF-8 byte columns for the candidates.
- Candidates come from another indexed language, have at least two calls,
  and have the same number of calls as the origin. Files with parse errors
  are skipped.
- Distance is the absolute difference in indexed parameter counts plus the
  sum of the absolute differences in argument counts at each call position.
  A distance of zero is exact and a distance of one is near. The query
  returns up to 50 rows, ordered by distance, path, line, column and index ID.
- `reorderedBadge` has the same call arities in reverse order, which gives
  distance two. `changedTwice` changes both counts and also gives distance
  two. `directBadge` has fewer calls. `local_copy` is in the origin language.
  All four are excluded.

The query reads `files`, `functions`, `parameters`, `calls` and `arguments`.
Callee and parameter names, argument values, and execution order play no role
in the comparison. Spreads and default arguments can cause a difference
between indexed counts and runtime arity. Added calls, inlining and other
rewrites can hide real siblings. Identical shapes can occur by chance, even
for functions with unrelated behavior. Read the ranks as syntax evidence,
then inspect the candidate's behavior before relying on it.
