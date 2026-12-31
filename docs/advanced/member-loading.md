# Loading members from sibling fields

Start with [accepting inline settings or a file](../examples/file-sources.md)
for a complete helper, executable, and matching TOML files.

## Config-aware member loading

Use a mapping's `.load_from(reader)` when one member depends on other entries in
its surrounding configuration. The reader receives a borrowed `TableView` containing the complete
normalized input and returns the member's exact C++ value type. Other members keep
their ordinary assignment behavior:

```cpp
struct Options { int count = 0; };
auto options = bind<Options>()
    .field(Field::Int("legacy_count").optional())
    .field(Field::Int("count").optional(),
           member(&Options::count).load_from([](TableView input) {
               return input[input.contains("count") ? "count" : "legacy_count"].as<int>();
           }));
```

The one-argument `.field(declaration)` adds only a schema declaration. It is the
incremental equivalent of an unmapped declaration supplied through `bind<T>(schema)`.
It participates in validation and supplies no getter or assignment. It can later
be mapped with `.field("legacy_count", mapping)`. Required unmapped fields
need schema defaults if serialization is to succeed.

A `load_from()` reader runs even when its own input key is absent. Mark that key
optional when another input can supply its value. Missing required fields and
malformed supplied fields fail validation before any reader runs. Defaults and
schema validators also run first, so readers can use sibling defaults regardless
of declaration order. The view reflects input values, not previously assigned
C++ members. Views must not escape the callback.

Combine `.convert_with(writer)` and `.load_from(reader)` to retain a child binding
or local conversion for serialization. Without a conversion policy, writing uses
the member's default converter or the ordinary recursive binding fallback.
Properties use `property(getter, setter).load_from(reader)`; indexed elements use
`element(pointer, index).load_from(reader)`. Readers are copied into the binding
and may be mutable. With a custom reader, the conversion policy only needs to
support writing.

For example, an application can define its own helper that accepts either an
inline child table or a TOML path:

```cpp
template <class Parent, class Child, class Owner>
RecordBinding<Parent> with_file_source(
    RecordBinding<Parent> binding, std::string key, Child Owner::* pointer,
    RecordBinding<Child> child, std::string path_key)
{
    binding.field(Field::String(path_key).optional())
        .field(Field::Table(key, child.schema()).optional(),
               member(pointer)
                   .convert_with(child)
                   .load_from([child, key, path_key](TableView input) -> Child {
                       if (input.contains(path_key)) {
                           auto path = input[path_key].template as<std::optional<std::string>>();
                           if (path)
                               return tiny_schema::toml::load(*path, child);
                       }
                       return input[key].template as<Child>(child);
                   }));
    return binding;
}
```

The helper returns an ordinary `RecordBinding<Parent>`. The path takes precedence
when present and non-null; if neither input provides a child, loading throws.
An invalid supplied inline table still fails validation even when a path exists.
Use `add_validator()` if schema-only validation should also reject the absence
of both alternatives. The helper itself performs file I/O only during member
loading. Relative paths retain `toml::load()`'s working-directory semantics.

By default, this helper writes the resolved child inline. To retain and write the
path too, map the helper's declaration by name:

```cpp
// MyConfigSettings has a child member config and an optional<string> path_to_config.
auto settings = with_file_source(bind<MyConfigSettings>(),
    "config", &MyConfigSettings::config, bound_config, "path_to_config")
    .field("path_to_config", &MyConfigSettings::path_to_config);
```

For a `bound_config` that binds a floating-point `value` and a string `name`,
`input.toml` can supply the child inline:

```toml
[config]
value = 1.5
name = "example"
```

Alternatively, `input.toml` can reference a separate file:

```toml
path_to_config = "config.toml"
```

The referenced `config.toml` contains the child's fields at its root, without a
`[config]` header:

```toml
value = 1.5
name = "example"
```

Load either form with the same binding:

```cpp
auto loaded = tiny_schema::toml::load("input.toml", settings);
```

Input validation does not validate the C++ value returned by an arbitrary reader.
The reader owns that value's invariants, just as a custom constructor does; the
example uses the child binding for validation in either branch. Writing still
uses the getter, writer, and schema normally, without calling the reader.
`.initialize()` can create a non-default-constructible parent before these readers
and ordinary assignments run. The same `with_file_source()` helper works with
`bind<MyConfigSettings>().initialize(factory)` as its first argument.
`construct()` replaces all automatic assignment, including `load_from()` readers.
The destination member or property must be assignable when using `load_from()`.
Generic callback failures
include the field location and nested cause; sibling view errors retain their
own paths, and TOML loading errors retain the filename.
