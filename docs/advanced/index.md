# Advanced guide

These chapters explain the details behind the [worked examples](../index.md#worked-examples)
and show how to adapt the library to other application designs. Read the chapter
that matches what you need; the examples do not require reading this guide first.
For complete programs covering custom types, converters, construction, tagged
objects, and recursion, follow the [later worked examples](../index.md#go-further).

Unless shown otherwise, C++ snippets in this guide include
`<tiny_schema++/tiny_schema.hpp>` and use `using namespace tiny_schema;`.
Include the standard headers for the C++ types you use.

## Behavior and customization

Use the construction chapter for `.initialize()` and `.construct()`, the converter
chapter for custom types and containers, and member loading for inputs that depend
on sibling fields. The converter chapter also covers
[making a binding the default converter](converters.md#making-a-binding-the-default-converter).

```{toctree}
:maxdepth: 1

concepts
schemas
bindings
converters
conversion-context
member-loading
domain-types
values
toml
errors
```

## More complex configurations

```{toctree}
:maxdepth: 1

tagged
recursion
schema-export
reproducibility
```

The repository's larger simulation example combines a matrix, nested settings,
arrays and maps, optional input, and a cross-field check. See its
[settings definition](../../examples/simulation_settings.hpp),
[executable](../../examples/simulation.cpp), and [input TOML](../../examples/simulation.toml).
Run it from the library repository:

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_EXAMPLES=ON
cmake --build build
./build/tiny_schema_simulation examples/simulation.toml effective.toml
```

This example loads, saves, and reloads the settings; it does not run a simulation.
