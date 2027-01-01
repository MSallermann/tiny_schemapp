# Binding application objects

The worked examples show [initialization before member assignment](../examples/initialization.md)
and [construction of immutable objects](../examples/immutable-objects.md)
in complete programs. This chapter explains the mapping and construction rules.

## Bindings and domain types

`bind<T>()` defines a local record mapping with `schema()`, `from_config(config)`,
and `to_config(value)`. The schema is built from explicit `Field` declarations.
Bindings own their callbacks and converters; no global registration is used.
With `bind<T>(existing_schema)`, use `.field("name", mapping)` to map a
declared field while preserving its type, constraints, defaults, and definitions.
Mapped fields accept a name in place of a new `Field` declaration.

There are three field forms:

| Declaration | Purpose |
| --- | --- |
| `.field(declaration)` | Adds a schema field without mapping it to C++ storage. |
| `.field(declaration, &T::value)` | Shorthand for a direct data-member mapping. |
| `.field(declaration, mapping)` | Uses a mapping with named access and conversion policies. |

Build a mapping with `member(&T::value)`, `property(getter, setter)`, or
`element(&T::values, index)`. Each supports the same modifiers:

```cpp
.field(Field::Table("config", child.schema()).optional(),
       member(&Settings::config)
           .convert_with(child)
           .load_from(reader))
.field(Field::Int("count"), property(&Settings::count, &Settings::set_count))
.field(Field::Int("first"), element(&Settings::values, 0))
```

`convert_with(conversion)` selects a local converter or child binding.
`load_from(reader)` replaces loading with a callback over the surrounding config;
the conversion policy still handles writing. Without modifiers, mappings use the
value type's default converter or the recursive binding fallback. The modifiers
can appear in either order. They return new mappings, leaving the original
unchanged. Store or chain the returned mapping; adding a policy can change its
C++ type. Applying a modifier again replaces only that policy.

`property(getter)` is read-only and requires `construct()` for loading, as does a
const data member. Getters must accept a const record. Indexed mappings check
bounds during reading and writing and never resize the container; automatic
loading needs an assignable element and enough storage in `T{}` or the object
returned by `.initialize()`.

Positional getter/setter, converter, and index arguments are not accepted by
`field()`. Raw getters must be wrapped with `property(...)`.

By default, loading validates the entire config, creates `T{}`, and assigns the
named fields. `.initialize(factory)` supplies the starting object when `T{}` is
unsuitable, then the same assignments run. Fields are matched by name; assignments
run in mapping registration order. The record must be movable or copyable and all
mapped fields must support assignment. Missing optional fields retain their initial
C++ values. Setters may be member functions
taking a value, or callables taking `(T&, value)`; no setter return value is used.
Callbacks must be copyable.

## Custom construction

All loading paths apply the binding's schema, defaults, and validators first.
Choose how the C++ object is created:

| Policy | Creates the object | Runs mapped setters and `.load_from()` readers |
| --- | --- | --- |
| Default | `T{}` | Yes |
| `.initialize(factory)` | `factory(const Config&)` | Yes |
| `.construct(factory)` | `factory(const Config&)` | No |

Use `.initialize()` for a type that needs constructor arguments but still has
writable members. It supplies the starting object, then normal assignments run:

```cpp
struct Options
{
    explicit Options(int seed) : seed(seed) {}
    int seed;
    int count = 1;
};

auto options = bind<Options>()
    .field(Field::Int("seed").default_value(17), &Options::seed)
    .field(Field::Int("legacy_count").optional())
    .field(Field::Int("count").optional(),
           member(&Options::count).load_from([](TableView input) {
               const auto key = input.contains("count") ? "count" : "legacy_count";
               return input[key].as<int>();
           }))
    .initialize([](const Config& config) {
        return Options{config.get<int>("seed")};
    });

const Config input(make_table({{"legacy_count", 4}}), options.schema());
const auto loaded = options.from_config(input); // seed == 17, count == 4
```

The initializer sees all normalized values, including defaults, and can capture
application dependencies. Its returned object must be movable or copyable; it
need not be default-constructible or copy-assignable. Every mapped destination
still needs to support assignment. An initializer can also prepare a container's
size for `element()` mappings. Ordinary absent optional fields keep their values
from the initialized object. Supplied fields and schema defaults overwrite those
values; a `.load_from()` reader runs even when its optional field is absent.

Initializers are copied into the binding, can be mutable, and run once for each
record loaded. Registering them before or after fields has the same effect.
Captured references must outlive the binding, and callbacks must not retain
references to the temporary input `Config`. Initialization exceptions prevent
member assignment and propagate through the normal loading diagnostics.
Writing and schema-only validation do not invoke either construction factory.

`.initialize()` and `.construct()` are mutually exclusive: registering both throws
`Error` in either order. Repeating the same method replaces its previous factory.
Empty callbacks are rejected; failed registration leaves the existing factory
unchanged. `.construct()` remains useful for immutable or constructor-only
objects, where the factory must assemble every field itself; it bypasses all
mapped setters and `.load_from()` readers. Getter-only properties and const mapped
members require this complete construction path.

Domain values need not be represented as tables. A getter/setter pair can project
a unit or identifier wrapper to a scalar, with the conversion written explicitly:

```cpp
// Measurement::distance is a Distance wrapper with value() and Distance(double).
auto measurement = bind<Measurement>()
    .field(Field::Float("distance").min(0.0),
           property([](const Measurement& m) { return m.distance.value(); },
                    [](Measurement& m, double value) { m.distance = Distance{value}; }));
```

Ordinary getters serialize through the same converters as `to_value`. Application storage
representations can supply a converter and use automatic assignment, or use custom
construction when the parent requires it.

`T::schema()`, `T::from_config()`, and `T::to_config()` can delegate to a binding
to share its schema and conversions with typed TOML loading and writing.

## Arrays, tensors, maps, and tables

The C++ member or getter type determines the conversion. `Field` defines
the schema explicitly; a C++ container does not infer a field's constraints.
Both direct member pointers and getter/setter pairs support these shapes.
[Custom converters and containers](converters.md#custom-converters-and-containers) extend this
list to application storage types; the converter determines which serialized
shape to declare.

| C++ field type | Schema declaration | Conversion |
| --- | --- | --- |
| `std::vector<int>` | `Field::Int("items").array()` | Dynamic array; empty arrays are supported. |
| `std::array<int, 3>` | `Field::Int("axes").array(3)` | Fixed array; loading checks the C++ extent even if the schema omits it. |
| `std::vector<std::array<int, 2>>` | `Field::Int("pairs").array(2).array()` | Recursive conversion of nested containers. |
| `std::optional<T>` | A field for `T` with `.optional()` | Non-null values use the contained type's converter; an empty optional writes `Null`. See [optional values](values.md#optional-values). |
| `Tensor<double, 2>` | `Field::Float("matrix").tensor({Extent::Dynamic, 2})` | Owning row-major tensor with checked shape and scalar conversion. |
| `std::map<std::string, double>` | `Field::Map("weights", Field::Float(no_name).min(0.0))` | String-keyed map; `std::unordered_map` is also supported. |
| `TableValue` or `Config` | `Field::Table("options", options_schema)` | A normalized table, including defaults supplied by its schema. |
| Domain type or container of domain types | `Field::Table(...)`, `.array()`, or `Field::Map(...)` | A default or local converter, including a record binding. |
| Application or third-party container | Any shape chosen by its converter | `member(&T::value).convert_with(conversion)` or a default `converter<Container>` specialization. |

For example:

```cpp
struct Data
{
    std::vector<int> items;
    std::array<int, 3> axes{};
    Tensor<double, 2> matrix{{0, 0}, {}};
    std::map<std::string, double> weights;
    TableValue options;
};

auto data = bind<Data>()
    .field(Field::Int("items").min(0).array(), &Data::items)
    .field(Field::Int("axes").array(3), &Data::axes)
    .field(Field::Float("matrix").tensor({Extent::Dynamic, 2}), &Data::matrix)
    .field(Field::Map("weights", Field::Float(no_name).min(0.0)), &Data::weights)
    .field(Field::Table("options", {Field::Bool("enabled").default_value(true)}),
           &Data::options);

Data input{{1, 2}, {0, 1, 2}, Tensor<double, 2>{{1, 2}, {3.0, 4.0}},
           {{"first", 0.5}}, make_table({})};
Config saved = data.to_config(input);
Data restored = data.from_config(saved);
// restored.options contains enabled = true.
```

Arrays and maps can nest in either direction. A setter receives the complete
converted container rather than individual elements. Deserialization builds owning
containers; it does not load into `std::span` or other non-owning views. Custom
container allocator/comparator/hash state is not persisted; the destination
container uses its default-constructed state.

Tensor elements can be numeric, boolean, or string scalars. Conversion checks rank and rectangularity; declared extents and field
constraints are also enforced. As with `Config::get<Tensor<T, Rank>>`, dimensions that cannot
be observed after an empty dimension are returned as zero. The containing C++ type
must initialize any `Tensor` or `Config` members itself to be default-constructible,
as shown above for `matrix`, or use `.initialize()` to create the starting object.

Conversion errors such as a fixed-array length mismatch or scalar range overflow
throw `tiny_schema::Error`. Table schemas are applied before assignment, so nested
defaults and validation also work for arrays and maps of tables.

## Binding validators

Use `add_validator(callback)` to attach cross-field checks to a binding's schema:

```cpp
struct Interval { int begin, end; };
auto interval = bind<Interval>()
    .field(Field::Int("begin"), &Interval::begin)
    .field(Field::Int("end"), &Interval::end)
    .add_validator([](const Config& config) {
        if (config.get<int>("begin") >= config.get<int>("end"))
            throw Error("begin must precede end");
    });
```

The callback receives normalized values after defaults and nested validation.
Checks run in registration order when the binding loads or saves a value, and
when a `Config` is constructed with `binding.schema()`. Loading validates before
calling setters or a custom construction callback. Throw to reject a config;
`format_error()` includes the validator's cause and validation path.

Tagged bindings also support `add_validator`. Their callbacks see the discriminator
and selected payload, and run after the selected case's schema validators. Put
case-specific checks on the concrete record binding and shared checks on the
tagged binding.

`add_validator` returns the binding for chaining and rejects empty callbacks.
Bindings own their validators, which must be copyable. A tagged binding runs the
selected payload validators once, followed by its tagged validators, per read or
write. Separate operations, including config construction and later extraction,
can each validate values; validators should not depend on prior calls.
`toml::load(filename, binding)` applies the binding directly, without a separate
Config validation before conversion. A child binding still enforces its own
schema independently of the containing field's schema.
