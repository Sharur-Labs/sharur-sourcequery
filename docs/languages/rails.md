# Ruby and Rails

Sourcequery indexes `.rb` files, including ordinary Rails controllers,
models and services. The language in `OVERVIEW` and `files.language` is
`ruby`. Indexing reads the checkout and does not boot Rails or load gems.

Run the [controller and service example](../../examples/rails) from the repository root.

```sh
build/sourcequery examples/rails --pack examples/rails/tour.sql --strict
```

`DEFINITIONS 'compose'` finds the service class method by its declared name.
`CALLS FROM 'show'` lists the service call and the Rails `render` call.
`CALLS TO 'GreetingService.compose'` uses the written callee, including the
receiver. These commands include calls with parentheses and command-style
calls such as `GreetingService.compose recipient, greeting: greeting`.

`TRACE` follows the controller's `name` through the local `recipient` alias
to `GreetingService.compose` and on to `format_message`. It also follows
`greeting:` by keyword name. Supply `IN` and `FILE` to select a starting
method when several definitions have the same name.

## Coverage

- Definitions include named `def` methods, `def self.method`, and methods in
  `class << self` on a named class or module. Calls are indexed inside method
  bodies. An unqualified, receiver-free identifier with no arguments, such
  as `refresh`, is ambiguous in the syntax tree. Write `refresh()` or
  `self.refresh` to get an explicit call site.
- Static links cover same-file top-level methods, calls to methods of the
  same class or module using an implicit receiver or `self`, and class or
  module methods on literal constant receivers such as
  `Reports::Formatter.compose`. Use a leading `::` for an absolute receiver
  path. A relative receiver can match its written path or that path under
  the current method's owner. Multiple matching definitions stay ambiguous.
- Ordinary positional and named keyword arguments can map to parameters.
  Argument expansion, block forwarding, destructuring, positional hashes
  written as keywords, and positional parameters after optional or splat
  parameters can leave arguments unmapped.
- TRACE follows direct references and simple local assignments. Blocks
  can shadow local names. Assignment effects and implicit receiver
  dispatch across blocks are outside this analysis.
- Receiver types, inheritance, `super`, mixins, aliases, Rails autoloading,
  and metaprogramming such as `define_method` or `send` are outside static
  resolution. Rails-generated definitions, framework callbacks, associations,
  and routes are outside the call graph. ERB templates and extensionless
  files are outside Ruby discovery.
