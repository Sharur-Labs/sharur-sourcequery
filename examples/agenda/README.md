# Navigate the agenda card example

[`buildCard(title)`](agenda.js) gets a caption from [`makeCaption`](caption.js)
and passes it to [`makeCard`](board.js). From the repository root, open the
example and paste the statements from the [tour](tour.sql) at the
`sourcequery>` prompt.

```sh
build/sourcequery examples/agenda
```

1. `DEFINITIONS` finds `buildCard`. `CALLS TO` finds the caller of
   `makeCaption`, and `CALLS FROM` lists both calls that `buildCard` makes.
2. `LOCATE` finds the call and its `title` argument on line 5 of `agenda.js`.
3. `TRACE` follows `title` into `makeCaption` and then follows the `subject`
   alias into `formatCaption`. The third hop shows `makeCard(caption)` after
   the result returns through `makeCaption` to `buildCard`.
4. `LIFECYCLE` follows the value through both helper returns and the local
   `caption` assignment. The destination is `label` in `makeCard`, and its
   row shows `destination` and `reached`.

Sourcequery discovers [the `.sq` rules](rules/navigation.sq) inside the indexed
directory. `agenda-entry` labels the definition of `buildCard`.
`caption-handoff` labels the second trace hop at `caption.js:7:12` and
`caption-sequence` labels the same hop when its preceding cross-file handoff
is visible. Add `TO 'formatCaption'` to the trace to see the second hop on its
own with the `caption-handoff` label.

The `agenda-title-input` label describes the `title` parameter of `buildCard`.
It appears on trace hops one and three, on the source parameter in the lifecycle
query and at the matching parameter use in `LOCATE ':title'`. The
`FUNCTION` and `PATH` conditions scope it to `buildCard` in `agenda.js`.
Use `.reload` after editing the rules in an open session.

Feed the whole tour to the shell to reproduce the transcript.

```sh
build/sourcequery examples/agenda < examples/agenda/tour.sql
```

Run the same tour as a CI query pack with strict coverage checks and JSON Lines
output. The `entry-point`, `title-handoffs` and `title-to-card` query records
include `labels`, with the matching row number and source location for each
label.

```sh
build/sourcequery examples/agenda --pack examples/agenda/tour.sql \
  --jobs 2 --strict --status-json
```
