# Modeled call routes

This experiment asks whether the indexed callers and callees connect two
specific definitions, and how the shortest route changes when you exclude a
waypoint. It can help locate alternate call paths before changing a shared
component. Each hop includes its call site, chosen definition, and an argument
link as source evidence.

## Run the experiment

From the repository root, build Sourcequery and the experiment with the usual
native build dependencies.

```sh
experiments/routes/build.sh
build/sourcequery-routes experiments/routes/fixture \
  page.py:7:1 canvas.py:1:1 cached.py:10:1
experiments/routes/verify.sh
```

The command takes an index root, a start definition, a destination definition,
and an excluded waypoint. Each definition anchor has an exact index-relative
path, a one-based line, and a one-based UTF-8 byte column. Use the native
index to look up the coordinates of a definition.

```sql
SELECT files.path, functions.name, functions.line, functions.column
FROM functions JOIN files ON files.id = functions.file_id
WHERE functions.name IN ('page', 'draw', 'cache');
```

In the fixture, `page(person)` calls both `viaCache(person)` and `fresh(person)`.
The first route continues through `cache(person)` to `draw(person)`. The shorter
route calls `draw('sample')` inside `fresh`. Excluding `cache` preserves that
shorter route. To see a case where the waypoint changes the shortest route, run
the same comparison from `comparison(person)`.

```sh
build/sourcequery-routes experiments/routes/fixture \
  page.py:14:1 canvas.py:1:1 cached.py:10:1
```

The first route then goes straight through `cache` in two hops. The route
avoiding `cache` takes three hops through `backup` and `fresh`.

## Compare with TRACE

```sh
build/sourcequery experiments/routes/fixture \
  -q "TRACE PARAMETER 'person' IN 'page' FILE 'page.py' DEPTH 6"
```

This parameter trace reaches the `fresh(person)` call, where the forwarding
ends. The definition-to-definition route continues to `draw('sample')` because
the literal has a resolved argument link to `draw`, independent of `person`.

## Search and coverage

Each call site becomes one edge when its positive, resolved argument links
identify one target definition. Multiple linked arguments at that site count
as one hop. Distinct call sites on the same line keep their byte columns. A
breadth-first search visits each definition once and breaks equal-length ties
by call-site line and byte column. It explores up to 32 hops, 5,000 expanded
definitions, and 50,000 inspected edges per search.

The report distinguishes an exhausted modeled graph from a search that stopped
at a limit. It lists uncertain call sites from the definitions it expanded,
including calls with zero indexed arguments, unresolved targets, ambiguous
targets, or unmapped arguments. A call with at least one positive link can
contribute a route even when other arguments at the site are unmapped. The
fixture includes two self-cycles, an ambiguous call, an unresolved call and
a zero-argument call. `cycleOnly` has no modeled route to `draw`.

Use the result as static navigation evidence. The resolver models a subset of
the indexed syntax, and runtime reachability depends on control flow, dispatch,
and the build. A missing route gives no guarantee about actual call paths or
architectural policy. The two searches cover the graph that the native index
can establish through positive argument links.
