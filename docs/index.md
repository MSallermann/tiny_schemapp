# tiny_schema++

Load a TOML file into an ordinary C++ settings object, check the input, and save
the settings your program uses.

Start with [setup](getting-started.md), then follow the examples in order. Each
includes complete C++ and the TOML values it reads or writes. The first six
build one small settings object; later examples focus on larger application
problems using the same patterns.

```{toctree}
:maxdepth: 1
:caption: Start here

getting-started
```

## Worked examples

Begin with loading and saving two fields, then add defaults, optional input,
a nested table, a list, and a check involving two fields.

```{toctree}
:maxdepth: 1

examples/load-and-save
examples/defaults-and-checks
examples/optional-fields
examples/nested-settings
examples/lists
examples/related-fields
```

## Go further

Continue into reusable record mappings, tensor fields, custom C++ storage,
construction, and configurations whose structure varies at runtime. These are
worked programs: each shows the input, the implementation, and what happens
when you run it. The later examples generate an HTML reference from a binding's
schema and use named schemas to describe a file inventory with nested folders.
Value builders assemble configuration from application objects using
`make_table`, `make_array`, and `make_tensor`. The final examples wrap an existing
type with inline/file input choices and share per-call options across independent
components to control units and file paths when loading and saving.

```{toctree}
:maxdepth: 1

examples/record-collections
examples/tensor-fields
examples/custom-types
examples/custom-containers
examples/default-converters
examples/file-sources
examples/initialization
examples/immutable-objects
examples/tagged-configurations
examples/type-erasure
examples/recursive-configurations
examples/schema-export
examples/named-definitions
examples/value-builders
examples/configuration-wrappers
examples/shared-context
```

## Further reading

The [Advanced guide](advanced/index.md) explains the contracts and detailed
behavior behind the examples, including other ways to combine these features.
The API reference is available for looking up individual methods.

```{toctree}
:maxdepth: 1

advanced/index
api/index
development
```
