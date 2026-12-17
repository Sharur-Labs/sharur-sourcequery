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

RULE 'agenda-title-input'
  WHEN INPUT = 'title' AND FUNCTION = 'buildCard' AND PATH = 'agenda.js'
  EMIT 'This parameter supplies the title shown on the agenda card';
```

When you run a matching command, the rule labels the rows it returns. The
tree format places trace labels below the associated argument handoffs.
Classic traces and other supported commands list labels after the result,
with the source file, line and UTF-8 byte column. Rules in different files
are applied in relative path order, and rules in the same file follow their
declaration order.

## Rule syntax

```text
RULE 'name'
  WHEN condition [AND condition ...]
  [THEN condition [AND condition ...]] ...
  EMIT 'message';
```

Keywords are case-insensitive. Text comparisons are exact and case-sensitive.
Write two single quotes to include a quote in a string. SQL-style line comments
(`--`) and block comments (`/* ... */`) are accepted. A rule name can contain
1–128 bytes and a message or comparison value can contain 1–1,024 bytes.
Each field can appear once per condition group. All conditions in a group
must match the same row.

| Condition | Meaning |
| --- | --- |
| `BUILTIN = 'TRACE'` | Selects a command. The other values are `'LIFECYCLE'`, `'LOCATE'`, `'CALLS TO'`, `'CALLS FROM'`, `'ARITHMETIC'` and `'DEFINITIONS'`. |
| `HOP = 2` | Counts handoffs in TRACE from 1 and events in LIFECYCLE from 0. Also accepts `>=` or `<=` with a non-negative integer. |
| `FANOUT >= 2` | Counts the outgoing argument edges from the same parent in the selected TRACE tree, including the current handoff. The `TO` filter can reduce this count. Also accepts `=` or `<=` with a non-negative integer. |
| `STATUS = 'terminal'` | Matches the status reported on a TRACE or LIFECYCLE row. |
| `CROSSES_MODULE = TRUE` | Matches a TRACE handoff whose caller and target are in different indexed files. Use `FALSE` for the same file. Both paths must be known. |
| `FUNCTION = 'greet'` | Matches the named function on a result row. For TRACE and CALLS it is the caller. |
| `CALLEE = 'preview'` | Matches the call name on a TRACE, LOCATE or CALLS row. |
| `DEFINITION = 'greet'` | Matches an exact function name on a DEFINITIONS row. |
| `PATH = 'agenda.js'` | Matches the exact repository-relative source path of the current row for any supported command. |
| `KIND = 'assignment'` | Matches the `kind` column on a LIFECYCLE row, for example `'parameter'`, `'argument'`, `'assignment'` or `'return'`. |
| `ARITHMETIC = 'operator'` | Matches a Rust binary operator on an ARITHMETIC row. Method families are `'checked'`, `'saturating'` and `'wrapping'`. |
| `OPERATION = '+'` | Matches the exact binary operator (`+`, `-`, `*`) or method name such as `'checked_add'` on an ARITHMETIC row. |
| `INPUT = 'title'` | Matches a named formal parameter on TRACE, parameter-use LOCATE and LIFECYCLE parameter rows. Available in rules with a single condition group. |

A field that is absent from a result row cannot meet a condition. Rules only
run on the supported built-ins. They use the rows selected by the query and
its filters. A narrow `TRACE ... TO ...` can hide earlier handoffs. A narrow
`DEFINITIONS ... FILE ...` can leave out definitions in other files.

The index traversal skips symlinks and the existing excluded directories,
including `.git`, `build`, `dist` and `node_modules`. A malformed rule file
produces a warning with its location, and Sourcequery skips its declarations.
Other files continue to load.

For TRACE, `INPUT` matches the parameter in the current caller. For a query
such as `LOCATE ':title'`, it matches the formal parameter behind each use,
including uses through an alias. A LOCATE `CALLEE` condition can match a use
inside a call argument. For LIFECYCLE, `INPUT` matches the `symbol` on rows
with `kind = 'parameter'`. Combine `INPUT` with `FUNCTION` and `PATH` to
describe a particular function input. Matches come from formal parameters
declared in the source code. Supply any interface, field or origin
description in the `EMIT` message.

`INPUT = '*'` matches any non-empty formal parameter name on the row.
Other text comparisons treat `'*'` as literal text.

```sql
RULE 'agenda-card-inputs'
  WHEN INPUT = '*' AND FUNCTION = 'buildCard' AND PATH = 'agenda.js'
  EMIT 'This parameter is part of the agenda card interface';
```

The short forms `CALL TO` and `CALL FROM` trigger the same rules as
`CALLS TO` and `CALLS FROM`.

Use `ARITHMETIC [FILE value] [LIMIT n]` to list Rust arithmetic sites
and apply [operation labels](agent-tool.md#label-rust-operations).
Method families match the spelling of a dot call, independent of type.
Python exposes matches in `Index.query("ARITHMETIC").labels`.

## Label a sequence of connected rows

`THEN` follows a direct parent-to-child link in the query results. You can
chain multiple `THEN` groups. The first group must include
`BUILTIN = 'TRACE'` or `BUILTIN = 'LIFECYCLE'`. Use `BUILTIN` only in that
first group. `INPUT` is available only in rules without `THEN`.

```sql
RULE 'caption-sequence'
  WHEN BUILTIN = 'TRACE' AND PATH = 'agenda.js' AND CROSSES_MODULE = TRUE
  THEN PATH = 'caption.js' AND CALLEE = 'formatCaption'
  EMIT 'The title crosses into the caption module and reaches the formatter';

RULE 'caption-return'
  WHEN BUILTIN = 'LIFECYCLE' AND PATH = 'layout.js' AND KIND = 'assignment'
  THEN PATH = 'layout.js' AND KIND = 'return'
  EMIT 'The caption helper returns the value through a local alias';
```

The first rule labels the formatter handoff at `caption.js:7:12` in the
[agenda tour](../examples/agenda/README.md). Run the same TRACE with
`TO 'formatCaption'` and the earlier handoff is omitted, leaving no match
for the sequence. The second rule labels the return at `layout.js:3:3` in
the [lifecycle tour](../examples/lifecycle/README.md).

Each matched sequence adds one label to its final row per rule. Rows on
different branches cannot form a sequence, even if they appear next to
each other in the output. A LIFECYCLE row with `via = 'cycle'` can end
a sequence. Matching stops at that row.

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
