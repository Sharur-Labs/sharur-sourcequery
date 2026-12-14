# Write a rule for an argument tree

This experimental v0.2 grammar runs on the native argument walk used by TRACE. A rule describes an observation about the shape of a developer-selected tree. Save multiple rules as a SQL query pack to run them together.

```sql
RULE 'second-hop' WHEN HOP = 2 AND FANOUT >= 2
  EMIT 'Review the next handoff'
  ON TRACE PARAMETER 'name' IN 'greet' FILE 'board.js' DEPTH 4;
```

Run the [two example rules](../examples/handoffs/rules.sql) from the checkout.

```sh
build/sourcequery examples/handoffs --pack examples/handoffs/rules.sql --jobs 2 --strict
```

In [board.js](../examples/handoffs/board.js), greet calls preview twice. Each preview forwards its argument to card and footer. The first rule returns six rows. The second returns four, one for each second-hop argument on each route. A row on line 7 can have two different callers. Follow the breadcrumbs to tell them apart.

## Grammar

```text
RULE text WHEN condition [AND condition] EMIT text
  ON TRACE PARAMETER text [IN text] [FILE text] DEPTH n
condition = (HOP | FANOUT) (= | >= | <=) n
```

- Use a single-quoted string or a named text binding for each text value. Double a quote inside a string. A rule ID is 1–128 UTF-8 bytes and the message is 1–1,024 bytes. Neither accepts a NUL byte.
- HOP counts argument handoffs starting at 1. DEPTH sets the scope of the walk. Both accept integers from 1 to 16.
- FANOUT counts outgoing argument edges of the same parent on the same route, including the current edge, before filtering. Two forwarded arguments at one call count as two edges. The threshold accepts 1 through 1,000,000.
- Use each metric at most once. TO and LIMIT are rejected so a filtered subset cannot change sibling counts.
- Use the Qt workspace's **Build rule** form to load an editable statement. Open a row to jump to its argument. The same SQL file works with **Open script**.

## Interpreting results

Each row contains the rule ID, index-relative file path, one-based line and UTF-8 byte column, argument snippet, message, hop, fanout and route breadcrumbs. The snippet comes from the indexed argument. A multiline argument can span several source lines. The terminal escapes control characters. Breadcrumbs identify the calls, while the result coordinates identify the argument.

A match is a query result. It does not set an error exit code. Use `--status-json` for ordered status and count records in CI. Use normal output for the evidence. An incomplete index or output cap can hide matches. Use `--strict` to flag those conditions. The declared depth is a search boundary and reaching it does not by itself fail strict mode. Unresolved calls and cycles stop propagation. A zero count only describes this bounded model.
