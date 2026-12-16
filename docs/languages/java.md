# Java

Sourcequery discovers `.java` files and parses them with Tree-sitter. It
indexes methods and explicit constructors in classes, interfaces, enums and
records. For compact record constructors, parameter locations refer to the
record header. Definitions use simple names, so `DEFINITIONS 'render'`
can return declarations from several types and overloads.

Try the [Java example](../../examples/java) from the repository root.

```sh
build/sourcequery examples/java --pack examples/java/tour.sql
```

`CALLS FROM` finds explicit calls inside the named method or constructor.
`CALLS TO` matches the written callee, such as `this.render`,
`Formatter.display` or `new Greeter`. Method references, initializer
blocks, field initializers and lambda bodies are outside this coverage.
Methods of local and anonymous classes appear as separate definitions.

`TRACE` tracks parameters as they flow through direct arguments, local
initializers and simple assignments. It can follow an unqualified or
`this` call to a method declared by the same type. It can also follow
calls to static methods written with a same-package type, a qualified
type name, an explicit type import or an explicit static member import.
Java package names come from source declarations.

Resolution compares argument counts. Overloads still compatible by count
produce `ambiguous`, and vararg elements have no individual parameter
binding. A qualified call is also ambiguous if the same type is indexed
from multiple source roots and the caller has no local declaration to use. Calls through value receivers, `super`, explicit method type
arguments and constructor invocations remain visible for navigation.
Runtime dispatch, inheritance, wildcard imports, pattern-variable scopes,
field value flow and compiler-generated members are outside the model.
