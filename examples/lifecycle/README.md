# Follow the caption helper's return

Run the [lifecycle tour](tour.sql) from the repository root.

```sh
build/sourcequery examples/lifecycle < examples/lifecycle/tour.sql
```

The first query follows `title` through the caption helper and to the
`item` parameter in `show`. The [caption-return rule](rules/navigation.sq)
follows the direct link from the assignment of `line` to its return. The
label appears at `layout.js:3:3`, where the helper returns the alias.

Use `--pack examples/lifecycle/tour.sql --status-json` to see the label
on row 5 of the first query record. See the [LIFECYCLE command
reference](../../docs/lifecycle.md) for the other events and columns.
