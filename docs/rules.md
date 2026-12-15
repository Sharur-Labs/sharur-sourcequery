# Add navigation labels to query results

Save declarations in a UTF-8 file with the `.sq` extension under the directory
you pass to Sourcequery. Sourcequery loads the file when it builds the index
for a one-shot query, a query pack or a shell session. In the shell, use
`.reload` to read the latest source and rule files.

```sql
RULE 'second-hop' WHEN BUILTIN = 'TRACE' AND HOP = 2 AND FANOUT >= 2
  EMIT 'Review the next handoff';

RULE 'entry point' WHEN DEFINITION = 'greet'
  EMIT 'Start here to follow the greeting';

RULE 'calling the preview' WHEN BUILTIN = 'CALLS TO' AND FUNCTION = 'greet'
  EMIT 'Open the greeting caller';
```

When you run a matching command, the rule labels the rows it returns. The
tree format places trace labels below the associated argument handoffs.
Classic traces and other supported commands list labels after the result,
with the source file, line and UTF-8 byte column. Rules in different files
are applied in relative path order, and rules in the same file follow their
declaration order.

## Rule syntax

```text
RULE 'name' WHEN condition [AND condition ...] EMIT 'message';
```

Keywords are case-insensitive. Text comparisons are exact and case-sensitive.
Write two single quotes to include a quote in a string. SQL-style line comments
(`--`) and block comments (`/* ... */`) are accepted. A rule name can contain
1–128 bytes and a message or comparison value can contain 1–1,024 bytes.
Each field can appear once per rule and all its conditions must match.

| Condition | Meaning |
| --- | --- |
| `BUILTIN = 'TRACE'` | Selects a command. The other values are `'LIFECYCLE'`, `'LOCATE'`, `'CALLS TO'`, `'CALLS FROM'` and `'DEFINITIONS'`. |
| `HOP = 2` | Counts handoffs in TRACE from 1 and events in LIFECYCLE from 0. Also accepts `>=` or `<=` with a non-negative integer. |
| `FANOUT >= 2` | Counts the outgoing argument edges from the same parent in the selected TRACE tree, including the current handoff. The `TO` filter can reduce this count. Also accepts `=` or `<=` with a non-negative integer. |
| `STATUS = 'terminal'` | Matches the status reported on a TRACE or LIFECYCLE row. |
| `CROSSES_MODULE = TRUE` | Matches a TRACE handoff whose caller and target are in different indexed files. Use `FALSE` for the same file. Both paths must be known. |
| `FUNCTION = 'greet'` | Matches the named function on a result row. For TRACE and CALLS it is the caller. |
| `CALLEE = 'preview'` | Matches the call name on a TRACE, LOCATE or CALLS row. |
| `DEFINITION = 'greet'` | Matches an exact function name on a DEFINITIONS row. |

A field that is absent from a result row cannot meet a condition. Rules only
run on the supported built-ins. They use the rows selected by the query and
its filters. A narrow `TRACE ... TO ...` can hide earlier handoffs. A narrow
`DEFINITIONS ... FILE ...` can leave out definitions in other files.

The index traversal skips symlinks and the existing excluded directories,
including `.git`, `build`, `dist` and `node_modules`. A malformed rule file
produces a warning with its location, and Sourcequery skips its declarations.
Other files continue to load.

A parameter query such as `LOCATE ':name'` applies `LOCATE` rules at each
use of the parameter or its alias. A `CALLEE` condition can match a use
inside a call argument. The short forms `CALL TO` and `CALL FROM` trigger
the same rules as `CALLS TO` and `CALLS FROM`.

## Use labels in CI

```sh
sq . --status-json -q "DEFINITIONS 'greet'"
```

When a query has matches, its JSON status record includes a `labels` array.
Each entry includes a one-based result `row`, repository-relative `path`,
`line`, `column`, `rule` name and `message`. Query packs report labels with
each query in pack order. Labels leave query row counts and exit status
unchanged. Rule-file warnings count toward incomplete coverage in
`--strict` mode. Queries still run and report their results.
