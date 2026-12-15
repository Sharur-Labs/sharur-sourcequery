# C# indexing

SourceQuery discovers `.cs` files and reports them as `csharp` in `OVERVIEW`.
The native executable and Python wheel use the same pinned Tree-sitter grammar.

`DEFINITIONS` finds methods, constructors and local functions with bodies.
`CALLS FROM` lists invocations and explicitly typed object creation within those
bodies. `CALLS TO` and the `TO` clause of `TRACE` match the written callee,
including qualifiers, generic arguments and the `new` keyword for constructors.

```sh
sq examples/csharp < examples/csharp/tour.sql
```

The tour follows `Greeter.Welcome`'s `name` through the alias `recipient` and
into `Formatter.Format` in a separate file. For a resolved target, `TRACE`
binds positional and named arguments to their parameters. Dot-qualified static
calls can resolve to indexed types in the caller's namespace, and unqualified
or `this.` calls can resolve to a single non-virtual method in the caller's
type. Explicitly typed creation can resolve to a single declared constructor.

## Limitations

- SourceQuery indexes syntax from source files. It does not load project
  references, conditional compilation settings, compiler symbols or generated
  members. Duplicate qualified definitions under the same index root can be
  ambiguous across projects.
- Linking omits overload selection, generic call targets, imports and using
  aliases, extension methods, inheritance, virtual dispatch, delegate calls,
  arbitrary instance receivers and inferred constructor types. Calls with
  written generic arguments or dynamic receivers can still appear in navigation.
- Local functions are indexed as separate definitions. Calls to them and values
  captured from enclosing scopes do not resolve. Top-level statements, lambda
  bodies, accessors, operators and implicit constructors are outside the
  extraction scope.
- Parameter flow models source-level argument expressions and simple local
  assignments. Passing a simple variable as `out` clears its previous source
  after the call. Values written through `ref` or `out` and expanded `params`
  arguments are outside the flow model.
