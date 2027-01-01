# Per-call application options

`ReadContext` and `WriteContext` carry application-owned options through a load
or save. Use them for a base directory, a name-resolution service, output units,
or a choice of representation. They do not define those policies or retain them
in the binding. See the [complete configuration wrapper example](../examples/configuration-wrappers.md)
for inline/file loading and two output representations using one binding.
[Share context across independent components](../examples/shared-context.md)
is a complete print-job example with independent options for units and file paths,
including scoped overrides and the resulting TOML exports.

## Independent components, one context

A context can carry several unrelated objects at once. Each component defines
its own option or service type and requests only that type with `get_if<T>()`:

```cpp
const geometry::Units units{0.01};
const files::Paths paths{"configs"};
const ReadContext context{units, paths};
// The geometry converter queries get_if<geometry::Units>().
// The file converter queries get_if<files::Paths>().
```

Neither component needs to know about the other's options. The application
assembles them at the load/save boundary; there is no shared application-options
base class or library registration. Namespaced option types remain distinct
even when they have the same name or members. Use distinct wrapper types if two
components both need, for example, their own directory; two bare
`std::filesystem::path` objects would have the same lookup key.

Use the same composition with `WriteContext`. An override with
`context.with(replacement)` affects only that exact option type and preserves
the options for unrelated components. The objects are borrowed; see
[ownership and scoped overrides](#ownership-and-scoped-overrides) below.

## Supply options at the call site

```cpp
struct LoadOptions { std::filesystem::path base_directory; };
struct SaveOptions { bool preserve_file_sources = false; };

const auto binding = make_potential_binding();
const LoadOptions load_options{"configs"};
const SaveOptions save_options{true};

const auto settings = tiny_schema::toml::load(
    "configs/input.toml", binding, ReadContext{load_options});
tiny_schema::toml::write_file(
    settings, "references.toml", binding, WriteContext{save_options});
```

The options are ordinary application types. tiny_schema does not infer a base
directory from a filename or decide what “preserve” means. The schema must still
accept the chosen output representation.

| Entry point | Default conversion | Explicit conversion |
| --- | --- | --- |
| Read a value | `view.as<T>(context)` | `view.as<T>(conversion, context)` |
| Read a field | `config.get<T>(name, context)` | `config.get<T>(name, conversion, context)` |
| Write a value | `to_value(object, context)` | `to_value(object, conversion, context)` |
| Read a record/tagged value | — | `binding.from_config(config, context)` |
| Write a record/tagged value | — | `binding.to_config(object, context)` |
| Load TOML | `toml::load<T>(filename, context)` | `toml::load(filename, binding, context)` |
| Write TOML | `toml::write_file(object, filename, context)` | `toml::write_file(object, filename, conversion, context)` |

Explicit-schema TOML loads accept `load<T>(filename, schema, context)` or
`load<T>(filename, schema, conversion, context)`. `to_table()` and `to_string()`
also accept context after the optional explicit conversion. Omission supplies an
empty context; callers do not need context for ordinary conversion.

## Consume options in a converter

A reader may accept `(ValueView, const ReadContext&)`; a writer may accept
`(const T&, const WriteContext&)`. Both operations remain callable through a const
converter reference. Each direction independently supports the ordinary signature
without context. When both forms exist, the contextual form takes precedence.

```cpp
struct Distance { double metres; };
struct Units { double metres_per_unit = 1.0; };

const auto distance = make_converter<Distance>(
    [](ValueView input, const ReadContext& context) {
        const auto* units = context.get_if<Units>();
        const double scale = units ? units->metres_per_unit : 1.0;
        if (!(scale > 0.0) || !std::isfinite(scale))
            throw Error("Distance units require a finite positive scale");
        return Distance{input.as<double>() * scale};
    },
    [](const Distance& value, const WriteContext& context) {
        const auto* units = context.get_if<Units>();
        const double scale = units ? units->metres_per_unit : 1.0;
        if (!(scale > 0.0) || !std::isfinite(scale))
            throw Error("Distance units require a finite positive scale");
        return to_value(value.metres / scale);
    });

const Units centimetres{0.01};
const Value input{25.0};
const auto length = ValueView(input).as<Distance>(distance, ReadContext{centimetres});
const auto output = to_value(length, distance, WriteContext{centimetres});
// length.metres == 0.25; output stores 25.0.
```

Include `<cmath>` for `std::isfinite`. The application owns the meaning and
validation of its options. `get_if<T>()` returns `nullptr` when absent; the
converter decides whether to use a default or throw a meaningful `Error`.
Reader failures retain the normal field/index path and nested cause. Context does
not change error wrapping, schema validation, or default application.

The same signatures work in a `converter<T>` specialization. For domain methods,
provide `static T from_config(const Config&, const ReadContext&)` and/or
`Config to_config(const WriteContext&) const`. The default domain converter
recognizes these even if no context-free overload exists.

## Forwarding through nested values

Record and tagged bindings, optional values, vectors, fixed arrays, string-keyed
maps, and recursive/deferred binding conversions forward context. Spans and
tensors forward it to their default element writers. Selecting an explicit
converter still takes precedence over default conversion; context does not replace
that selection. `ValueConverterFor` recognizes contextual operations too.

Custom converters must forward context when they delegate:

```cpp
Value write(const MyCollection& values, const WriteContext& context) const
{
    ArrayValue result;
    for (const auto& value : values)
        result.push_back(to_value(value, element_conversion, context));
    return Value{std::move(result)};
}
```

For a custom container that accepts an explicit element conversion, extend its
operations to `read(view, element_conversion, context)` and
`write(values, element_conversion, context)`, with the direction-appropriate
context type. Constrain these overloads to converters that can process the element
so they cannot accidentally treat a context as an element converter. Also provide
`read(view, context)` and `write(values, context)` for default conversion; delegate
these to the element-policy overload with your default element converter.
An ordinary custom converter remains usable, but its context-free operation cannot
forward options that it never receives.

`.construct()`, `.initialize()`, and `.load_from()` callbacks may accept a trailing
`const ReadContext&`. Their ordering and assignment rules are unchanged. A callback
that calls `config.get()` or a child binding must pass the context explicitly.
Neither `Config` nor `ValueView` stores an ambient conversion context.

`make_array()` and `make_tensor()` accept a trailing `WriteContext` for converting
their getter results or buffer elements. Table entries are converted eagerly:
use `make_table({{"child", to_value(child, context)}})` to supply context there.
Schemas, field defaults, and validators remain independent of conversion context.

## Ownership and scoped overrides

Contexts borrow their options and expose them through const pointers. Options may
be noncopyable. Contexts copy only the handles; **all option objects must outlive
the contexts and every conversion using them**. Temporaries are rejected:

```cpp
const Units centimetres{0.01};
WriteContext context{centimetres}; // OK: named object stays alive.
// WriteContext bad{Units{0.01}};  // Does not compile: would borrow a temporary.
```

Lookups use the exact static type, ignoring top-level `const`; they do not search
base classes. Multiple distinct option types can coexist, for example
`ReadContext{load_options, registry}`. Supplying the same type twice is a compile-time
error. Const access to a service does not make its internals thread-safe; that
remains the application's responsibility.

Use `with()` to derive a context for one nested operation:

```cpp
const LoadOptions child_options{nested_file.parent_path()};
const auto child_context = context.with(child_options);
return tiny_schema::toml::load(nested_file.string(), child_binding, child_context);
```

It adds or replaces options by type, retains other handles, and leaves the original
context unchanged. The replacement is borrowed too. Keep it alive until the
nested conversion finishes. Bindings never retain the supplied contexts, so the
same binding can be reused with different options on subsequent calls.
