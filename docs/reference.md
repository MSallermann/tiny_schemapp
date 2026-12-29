# tiny_schema++ reference

Start with the [README](../README.md) for a complete load–validate–save example.
This reference covers the public configuration API and its behavior in more detail.
Unless shown otherwise, C++ snippets use `<tiny_schema++/tiny_schema.hpp>` and
`using namespace tiny_schema;`. Add the standard headers for the C++ types you use.

- [Headers and value model](#headers-and-value-model)
- [Scalar types](#scalar-types)
- [Fields and shapes](#fields-and-shapes)
- [Field options](#field-options)
- [Nested arrays and tensors](#nested-arrays-and-tensors)
- [Constrained array and map entries](#constrained-array-and-map-entries)
- [Tagged tables](#tagged-tables)
- [Schema options](#schema-options)
- [Cross-field validation](#cross-field-validation)
- [Reading validated values](#reading-validated-values)
- [Domain types](#domain-types)
- [Bindings and domain types](#bindings-and-domain-types)
- [Constructing values](#constructing-values)
- [TOML I/O](#toml-io)
- [Errors](#errors)
- [Archiving reproducible runs](#archiving-reproducible-runs)
- [Single-header distribution](#single-header-distribution)
- [Build and tests](#build-and-tests)

## Headers and value model

| Header | Contents |
| --- | --- |
| `<tiny_schema++/schema.hpp>` | Format-independent values, schemas, validation, and typed access; standard library only. |
| `<tiny_schema++/toml.hpp>` | Schema layer plus TOML conversion, loading, and writing; requires toml++. |
| `<tiny_schema++/tiny_schema.hpp>` | Both layers. |

Parsers produce a `TableValue`. Constructing `Config(raw, schema, path)` validates
that table and applies defaults without modifying the input. The optional `path`
argument, often a filename, prefixes validation diagnostics.

The format-independent representation consists of:

- `Scalar`: `std::variant<double, std::int64_t, bool, std::string>`.
- `Value`: a scalar, an array, or a table.
- `ArrayValue`: `std::vector<Value>`.
- `TableValue`: `std::unordered_map<std::string, Value>`.

Use `value.holds<Scalar>()`, `value.holds<ArrayValue>()`, or
`value.holds<TableValue>()` to inspect a value, and `value.get<T>()` to access the
matching representation. Prefer the [typed accessors](#reading-validated-values)
when reading configuration fields.

Nested values have owning, deep-copy semantics. Copying a `Value`, `TableValue`,
or `Config` produces an independent value tree. Array order is preserved; table
and map key order is not.

## Scalar types

| Field constructor | Stored type | TOML example |
| --- | --- | --- |
| `Field::Float("temperature")` | `double` | `temperature = 300.0` |
| `Field::Int("steps")` | `std::int64_t` | `steps = 5000000000` |
| `Field::Bool("enabled")` | `bool` | `enabled = true` |
| `Field::String("file")` | `std::string` | `file = "trajectory.xyz"` |

Types are strict. An integer does not satisfy a float field, and a float does
not satisfy an integer field. Numeric bounds and allowed values must use the
field's scalar type: `.min(0.0)` for a float, `.min(0)` for an integer.

Integer values use the full signed 64-bit range. Ordinary integer literals work
in defaults and bounds. `get_single<int>()` remains valid when the value fits;
use `get_single<std::int64_t>()` for large counts. Accessors check the destination
range before narrowing or converting a negative value to an unsigned type.
Floating-point accessors also check range before narrowing from `double` to `float`.
These checks do not promise lossless precision when narrowing floating-point values.

Unsigned C++ inputs passed to `to_value` or `make_table` must not exceed
`INT64_MAX`; larger values throw rather than wrap or become floats. The full
`uint64_t` seed range therefore requires an explicit application-level encoding,
such as a validated string. TOML integers outside the signed 64-bit range are
rejected by the parser.

Float fields reject NaN and infinity, including scalar leaves of arrays, typed
map entries, and defaults. Unvalidated raw values do not carry that guarantee.
TOML date/time values are not supported by the value model.

Compatibility note: the integer alternative of `Scalar` is `std::int64_t`, not
`int`. Direct calls to `std::get<int>(scalar)` or `std::holds_alternative<int>`
must use `std::int64_t` instead, or be replaced with checked accessors.

## Fields and shapes

`Schema` holds named `Field` definitions. Named fields must have nonempty, unique
names. A table normally rejects keys that are not declared in its schema.

| Declaration | Shape |
| --- | --- |
| `Field::Float("temperature")` | One scalar. |
| `Field::Table("output", child_schema)` | A fixed group of named fields. |
| `Field::String("labels").array()` | An ordered array of scalar values. |
g| `Field::Table("entries", child_schema).array()` | An ordered array of tables. |
| `Field::Map("presets", child_schema)` | Arbitrary names, each mapping to a table with the same schema. |
| `Field::Float("matrix").array().array()` | Nested scalar arrays. |
| `Field::Float("box").tensor({3, 3})` | Rectangular nested scalar arrays with exact extents. |
| `Field::Float("matrix").tensor({Extent::Dynamic, 3})` | Rectangular nested scalar arrays with one dynamic extent. |

`Field::Single(name, kind)` is the general scalar constructor. The available
kinds are `FloatKind{}`, `IntKind{}`, `BoolKind{}`, and `StringKind{}`.
`Field::Array` and `Field::Map` also accept a `Type` instead of a child schema:

```cpp
const Schema schema{
    Field::Array("levels", Type::single(IntKind{})),
    Field::Map("weights", Type::single(FloatKind{}))};
```

`Type::single(kind)`, `Type::array(element_type)`, and `Type::table(schema)`
build reusable type descriptions. Use the field-based overloads below when
array elements or map values also need constraints.

## Field options

Chain these methods onto a field. Without a default or `.optional()`, a field
is required.

| Option | Applies to | Meaning |
| --- | --- | --- |
| `.array()` | Any field | Wrap its current type in an array; repeat to nest arrays. |
| `.array(n)` | Any field | Wrap its current type in an array with exactly `n` elements. |
| `.default_value(value)` | All shapes | Insert a value when the field is missing. For containers, supply a matching `Value`. |
| `.default_empty()` | Arrays | Default to an empty array; length constraints still apply. |
| `.optional()` | All shapes | Allow absence without inserting a value. A default takes precedence if both are set. |
| `.min(value)` | Numeric scalar leaves | Require values greater than or equal to the bound. |
| `.max(value)` | Numeric scalar leaves | Require values less than or equal to the bound. |
| `.greater_than(value)` | Numeric scalar leaves | Require values strictly greater than the bound. |
| `.less_than(value)` | Numeric scalar leaves | Require values strictly less than the bound. |
| `.allowed_values({ ... })` | Scalar leaves | Require an exact match to one of the values, including its type. |
| `.min_elements(n)` | Arrays | Require at least `n` elements in the outer array. |
| `.max_elements(n)` | Arrays | Allow at most `n` elements in the outer array. |
| `.label(text)` | All shapes | Store a descriptive label; it does not currently affect validation or error messages. |

Scalar constraints recurse through nested scalar arrays. They do not constrain
a whole table, map, or array of tables: put constraints on fields inside the
child schema instead. Array-length constraints count the outer array, not its
rows or the entries of a map. Length bounds must be nonnegative.

Numeric comparisons are exact; no epsilon is added. Each lower-bound setter
replaces the previous lower bound, and likewise for upper bounds. For example,
`.greater_than(0.0).min(0.0)` allows zero. Pass `std::nullopt` to a bound setter
to remove that bound.

### Defaults and absence

Defaults are checked against the field's constraints, and nested schemas are
applied when the values are normalized. A default for an inner field does not
make its containing table optional: the table must be supplied, marked optional,
or given its own default.

This schema defaults the entire table to `{}`, allowing the inner default to
be applied even when `output` is absent:

```cpp
const Schema schema{
    Field::Table("output", {
        Field::Int("every").min(1).default_value(100)})
        .default_value(make_table_value({}))};
const Config config({}, schema);
const auto every = config.get_table("output").get_single<int>("every");
```

An absent optional field stays absent, including during serialization. Call
`config.contains("name")` before accessing it. To serialize a `std::optional`
member of your own type, add the field to the output table only when it has a
value; see the [simulation example](../examples/simulation_settings.hpp).

## Nested arrays and tensors

The fluent `.tensor()` modifier describes rectangular nested scalar arrays.
Numeric extents are exact; `Extent::Dynamic` accepts any length in that
dimension. This example constructs and reads a 3D array without a parser:

```cpp
const Schema schema{
    Field::Int("grid").tensor({Extent::Dynamic, 2, 2})};
const auto raw = make_table({
    {"grid", std::vector<std::vector<std::vector<int>>>{
        {{1, 2}, {3, 4}}, {{5, 6}, {7, 8}}}}});
const Config config(raw, schema);
const auto grid = config.get_tensor<int, 3>("grid");
const auto value = grid(1, 0, 1);  // 6
```

The same declaration can use the fluent form, which takes its scalar kind from
the field constructor:

```cpp
Field::Int("grid").tensor({Extent::Dynamic, 2, 2});
```

`Tensor<T, Rank>` owns the converted values. Use `shape()` for the dimensions,
`operator()` for checked multidimensional indexing, and `data()` for the flat
row-major `std::vector<T>`. The schema rejects jagged arrays and scalar values
of the wrong kind, such as a string inside an integer tensor.

For exactly two rows of two values, use `Field::Float("matrix").tensor({2, 2})`.
Use `Field::Int("indices").tensor({2, 3})` for integer elements. The static
`Field::Tensor` factory remains available when the scalar kind is supplied as a
separate argument. A third extent adds a third array level. The extent list
must be nonempty.

The older low-level helpers remain available: `get_nested_array<T>` reads two
array levels into nested vectors, while `get_flat_array<T>` flattens scalar
leaves in row-major order. Prefer `get_tensor<T, Rank>` when the data has a
known rank and should be accessed as a tensor.

## Constrained array and map entries

An unnamed field made with `no_name` describes each entry's values and constraints:

```cpp
const Schema schema{
    Field::Map("weights", Field::Float(no_name).min(0.0).max(1.0)),
    Field::Array("levels", Field::Int(no_name).min(0))};
```

Its TOML can be:

```toml
weights = { first = 0.5, second = 1.0 }
levels = [0, 2, 4]
```

The unnamed field is a value specification, not a key that is discarded or an
extra `value = ...` table entry. It may describe a scalar or arrays of scalars.
It cannot have a default or be optional. Ordinary schema fields must have names.
For table-valued entries, use a child schema instead.

## Tagged tables

`Schema::Tagged` selects a schema for the current table using a string discriminator:

```cpp
const auto frame_schema = Schema::Tagged("kind", {
    {"none", Schema{}},
    {"three_atom", Schema{
        Field::Int("i").min(0),
        Field::Int("j").min(0),
        Field::Int("k").min(0)}}});
const Config frame(tiny_schema::toml::from_file("frame.toml"), frame_schema);
const auto kind = frame.get_single<std::string>("kind");
```

```toml
kind = "three_atom"
i = 0
j = 1
k = 2
```

No containing table is needed. A domain object's `schema()` can return this schema
and its `to_config()` can serialize the discriminator and payload at the root.
The same schema can be reused in `Field::Table`, arrays of tables, and `Field::Map`.

`Field::Tagged(name, discriminator, alternatives)` is a convenience wrapper for
`Field::Table(name, Schema::Tagged(discriminator, alternatives))`:


```cpp
const Schema schema{
    Field::Tagged("surface", "kind",
        std::unordered_map<std::string, Schema>{
            {"none", Schema{}},
            {"constant", Schema{Field::Float("value").default_value(1.0)}},
            {"polynomial", Schema{Field::Float("coefficients").array()}}})};
```

```toml
[surface]
kind = "constant"
# value defaults to 1.0 for this alternative.
```

Alternative schemas describe payload fields and must not redeclare `kind`.
The library adds and validates the discriminator field in each alternative,
then applies that alternative's defaults. Input must contain a supported string
tag so the alternative can be selected. Unknown tags and invalid payloads fail
validation. Read the resulting table with `config.get_table("surface")`.

Alternatives must be ordinary field-based schemas; they may contain tagged fields.
Put fields and extra-entry rules in the alternatives, rather than on the tagged
schema itself. Each alternative retains its defaults, constraints, and validators.
Validators added to the tagged schema run after the selected alternative's validators
and receive the complete normalized table, including the discriminator. All
alternative definitions are checked even when an alternative is not selected.

Add variants to an existing tagged schema with the chainable `add_case` method:

```cpp
auto schema = Schema::Tagged("kind", {
    {"three_atom", ThreeAtomFrame::schema()},
    {"water_frame", WaterFrame::schema()}});
schema.add_case("sum", Sum::schema());
```

`add_case(tag, payload_schema)` mutates the schema and returns `Schema&`. It uses
the same payload rules as `Schema::Tagged`, preserving defaults, constraints,
extra-entry rules, and validators. Duplicate or empty tags, a non-tagged receiver,
and payloads that redeclare the discriminator or are themselves tagged throw
`Error` without inserting a case. Payload definition checks still occur during
`schema.validate()` or config construction. Register cases before copying or
embedding the schema; registration does not update earlier copies.

## Schema options

These are members of `Schema`, not chained `Field` methods.

| Member | Default | Meaning |
| --- | --- | --- |
| `allow_extra_entries` | `false` | Reject unknown keys. Set to `true` to accept and retain them. |
| `extra_entry_type` | `std::nullopt` | When extra entries are allowed, validate each against this `Type`. |
| `extra_entry_field` | `std::nullopt` | Validate extra entries against an unnamed field, including constraints; takes precedence over `extra_entry_type`. |

With neither entry specification, allowed extra values are retained without
schema validation. `Field::Map` configures an open table schema for you, setting
the entry type or constrained field as appropriate.

Schema definitions are checked automatically when constructing a `Config`.
This catches duplicate or empty names, invalid defaults, incompatible constraint
types, and misplaced or inconsistent array-length constraints. Call
`schema.validate()` to check a definition without constructing a configuration.

## Cross-field validation

Use `schema.add_validator` for relationships involving more than one field.
Validators run after defaults, nested schemas, and field constraints. Errors
automatically include the table path, including when a schema is reused
inside another table, array, or map:

```cpp
Schema interval{Field::Int("start"), Field::Int("end")};
interval.add_validator([](const Config& config) {
    const auto start = config.get_single<std::int64_t>("start");
    const auto end = config.get_single<std::int64_t>("end");
    if (start >= end)
        throw Error("start must be less than end");
});
```

The callable receives `const Config&`; reject invalid
combinations by throwing an exception. Validators should be safe to run again,
since typed extraction or later serialization may construct another `Config`.

## Reading validated values

These methods are called on a `Config`:

| Method | Result |
| --- | --- |
| `contains(name)` | Whether a field is present after defaults have been applied. |
| `at(name)` | A `const Value&`; throws if the field is absent. |
| `values()` | A `const TableValue&` containing normalized values. |
| `get_single<T>(name)` | A scalar converted to `T`, or a domain object constructed from a table. |
| `get_table(name)` | A child `Config` containing already-normalized values. |
| `get_table(name, factory)` | The factory result for a table; an alias of `get_single(name, factory)`. |
| `get_array<T>(name)` | A `std::vector<T>`, preserving element order. |
| `get_map<T>(name)` | A `std::unordered_map<std::string, T>`. |
| `get_single(name, factory)` | The factory result for a table. |
| `get_array(name, factory)` | A vector of factory results, preserving element order. |
| `get_map(name, factory)` | A string-keyed map of factory results. |
| `get_flat_array<T>(name)` | A flattened `std::vector<T>` of scalar leaves in row-major order. |
| `get_tensor<T, Rank>(name)` | A rectangular `Tensor<T, Rank>` with `shape()`, `data()`, and checked `operator()`. |
| `get_tensor<T, Rank>(name, factory)` | The factory result for a parsed `Tensor<T, Rank>`. |

The free functions `get_single<T>(value, path)`, `get_array<T>(value, path)`,
`get_nested_array<T>(value, path)`, `get_flat_array<T>(value, path)`, and
`get_tensor<T, Rank>(value, path)` read raw `Value` objects with type/range
checks. They do not apply a schema or its defaults.
Use `std::string`, not `const char*`, when reading strings.

### Constructing objects with a factory

Pass a callable accepting `const Config&` to select and construct domain objects,
including polymorphic objects. For example, given this configuration:

```toml
[coordinate]
kind = "distance"
i = 2
j = 5
```

The factory receives the **child table**, so it reads `"kind"`, `"i"`, and `"j"`
directly. It constructs and returns your application object:

```cpp
// InternalCoordinate and Distance are application-defined types.
std::shared_ptr<InternalCoordinate> internal_coordinate_from_config(
    const tiny_schema::Config& child)
{
    const auto kind = child.get<std::string>("kind");
    if (kind == "distance") {
        return std::make_shared<Distance>(
            child.get<int>("i"), child.get<int>("j"));
    }
    throw std::runtime_error("Unknown coordinate kind: " + kind);
}

auto coordinate = config.get_single("coordinate", internal_coordinate_from_config);
// Inferred type: std::shared_ptr<InternalCoordinate>
```

The getter finds `"coordinate"` in the parent config, creates a child `Config`
containing that table, and invokes the factory with it. The factory does not need
to look up `"coordinate"` again. `get_table("coordinate", internal_coordinate_from_config)`
is equivalent.

For arrays of tables or maps of tables, the same factory receives one child config
per element or map entry. Given corresponding fields in the parent configuration:

```cpp
auto coordinates = config.get_array("coordinates", internal_coordinate_from_config);
auto named = config.get_map("named_coordinates", internal_coordinate_from_config);
// Inferred types: std::vector<std::shared_ptr<InternalCoordinate>> and
// std::unordered_map<std::string, std::shared_ptr<InternalCoordinate>>, respectively.
```

Function pointers, lambdas, and stateful callables are supported, including move-only
callables and results such as `std::unique_ptr`. Results are returned by value.
The callable is invoked as an lvalue
without copying it, once for each table on a successful call. Arrays preserve order;
maps preserve keys without specifying iteration order. Empty collections do not
invoke the factory.

Factories receive an owning child `Config` made from the already-normalized table,
including defaults inserted by the parent schema. The getter does not infer a schema
from the result type or apply additional validation. Ordinary typed `get_single<T>()`,
`get_array<T>()`, and `get_map<T>()` use the same factory implementation with
`T::from_config`; none of them calls `T::schema()`. Primitive getters continue to
check and convert scalar values.

Single values must be tables; array elements and map values must also be tables.
Factory exceptions retain their cause and gain the field, array-index, or map-key
context through `format_error`. A factory must not retain references into its temporary
child config. Type selection and inheritance remain entirely application-defined.

`get_table(name, factory)` is an alias of `get_single(name, factory)`. Its
`get_table(name, schema, factory)` overload also supports explicit child validation.
Calling `get_table(name)` alone still returns the normalized child `Config`.

Tensor factories instead receive `const Tensor<T, Rank>&`, after the existing
parser checks scalar conversions, rank, and rectangular shape:

```cpp
auto matrix = config.get_tensor<double, 2>("matrix", [](const Tensor<double, 2>& tensor) {
    return std::make_unique<Tensor<double, 2>>(tensor);
});
```

The factory can construct an application-specific matrix or tensor type from
`shape()` and row-major `data()`. Its return type is inferred, including move-only
results. Callables are invoked as lvalues without copying. Parsing failures do not
invoke the factory; factory exceptions include the field name. The parsed tensor
is temporary, so the result must not retain references into it. No schema validation
is added by this overload; tensor constraints belong in the parent schema.

### Explicit validation during extraction

Supply a schema to validate each child table before parsing it:

```cpp
// Typed domain objects
config.get_single<T>("item", schema);
config.get_array<T>("items", schema);
config.get_map<T>("items_by_name", schema);

// Caller-provided factories, including polymorphic results
config.get_single("item", schema, factory);
config.get_array("items", schema, factory);
config.get_map("items_by_name", schema, factory);
```

For arrays and maps, the schema describes each element or map value, not the
container. It may be a tagged schema. Defaults, field constraints, and validators
are applied before the parser runs; validation failures include the child path
and do not invoke its parser. Source values remain unchanged. Empty collections
return empty results without invoking validation or the factory.

The typed overloads require only `T::from_config`, and use the schema supplied by
the caller. To opt into the type's own schema, pass `T::schema()` explicitly.
These schema-taking overloads operate on domain objects constructed from tables;
primitive getters do not accept a table schema.

**Migration:** typed `get_array<T>` and `get_map<T>` no longer implicitly validate
against `T::schema()`. Pass it explicitly to retain that behavior, or declare the
required constraints in the parent schema.

### Creating a modified config

`config.with_values(additions, destination_schema)` returns a new validated `Config`.
The additions may be a `TableValue` or named entries using the same conversions as
`make_table`:

```cpp
auto config = frame_config.with_values(
    {{"kind", "three_atom"}}, MoleculeFrameSettings::schema());
```

Matching top-level keys are replaced; other values are retained. Nested tables and
arrays are replaced as whole values, rather than merged recursively. The complete
result is validated against the explicit destination schema, including defaults,
constraints, tagged-schema selection, and validators. Invalid results throw `Error`.
The original config and additions remain unchanged. Empty additions still validate
against the destination schema. Existing values, including defaults from the source
config, remain present and must be accepted by that schema.

## Domain types

A type can opt into conversion with these methods:

```cpp
struct Entry
{
    std::int64_t value;

    static Schema schema()
    {
        return {Field::Int("value").min(1)};
    }

    static Entry from_config(const Config& config)
    {
        return {config.get_single<std::int64_t>("value")};
    }

    Config to_config() const
    {
        return {make_table({{"value", value}}), schema()};
    }
};
```

`tiny_schema::toml::load<T>(filename)` requires `static Schema schema()` and
`static T from_config(const Config&)`. It parses and validates with the filename
as the root diagnostic path, then calls `from_config`. Neither a default
constructor nor `to_config()` is required for loading.

`config.get_single<T>(name)`, `get_array<T>(name)`, and `get_map<T>(name)` call
`T::from_config` on normalized child tables. Only `from_config` is required;
none of these getters applies `T::schema()` implicitly. Supply an explicit schema
as described above when additional validation is needed. Normally, declare the
child schema in the parent so validation happens at config construction:


```cpp
const Schema schema{
    Field::Table("entry", Entry::schema()),
    Field::Table("entries", Entry::schema()).array(),
    Field::Map("presets", Entry::schema())};
const Config config(make_table({
    {"entry", Entry{1}},
    {"entries", std::vector<Entry>{{2}, {3}}},
    {"presets", std::map<std::string, Entry>{{"first", {4}}}}}), schema);

const auto entry = config.get_single<Entry>("entry");
const auto entries = config.get_array<Entry>("entries");
const auto presets = config.get_map<Entry>("presets");
```

The matching TOML uses a table, an array of tables, and named child tables:

```toml
[entry]
value = 1

[[entries]]
value = 2
[[entries]]
value = 3

[presets.first]
value = 4
```

Writing an object requires only `Config to_config() const`. The explicit mapping
in that method decides which members are persisted; returning a `Config` applies
the schema supplied by the method. Check your mappings with a load/save/load test,
as the [simulation example](../examples/simulation_settings.hpp) does.

## Bindings and domain types

`bind<T>()` defines a local record mapping with `schema()`, `from_config(config)`,
and `to_config(value)`. The schema is built from explicit `Field` declarations.
Bindings own their callbacks and child bindings; no global registration is used.

The supported field forms are:

| Declaration | Loading behavior |
| --- | --- |
| `.field(field, &T::member)` | Assigns a writable scalar, container, tensor, table, or domain member from its named config value. |
| `.field(field, &T::array_member, index)` | Assigns the indexed element, with bounds checking. |
| `.field(field, getter, setter)` | Infers the conversion type from the getter and invokes the setter. |
| `.field(field, &T::member, child_binding)` | Converts a domain value, or container of domain values, through the explicit record binding, then assigns the member. |
| `.field(field, getter, setter, child_binding)` | Converts domain values through the explicit record binding, then invokes the setter with the complete field value. |
| `.field(field, getter)` | Serializes using the getter; a getter returning only a value requires custom construction for loading. |

Without a custom constructor, loading validates the entire config, creates `T{}`,
and assigns the named fields. The mapping does not depend on declaration order.
The parent must be default-constructible and all fields must support assignment.
Missing optional fields retain their C++ defaults. Setters may be member functions
taking a value, or callables taking `(T&, value)`; no setter return value is used.
Callbacks must be copyable.

### Arrays, tensors, maps, and tables

The C++ member or getter type determines the conversion. `Field` still defines
the schema explicitly; a C++ container does not infer a field's constraints.
Both direct member pointers and getter/setter pairs support these shapes:

| C++ field type | Schema declaration | Conversion |
| --- | --- | --- |
| `std::vector<int>` | `Field::Int("items").array()` | Dynamic array; empty arrays are supported. |
| `std::array<int, 3>` | `Field::Int("axes").array(3)` | Fixed array; loading checks the C++ extent even if the schema omits it. |
| `std::vector<std::array<int, 2>>` | `Field::Int("pairs").array(2).array()` | Recursive conversion of nested containers. |
| `Tensor<double, 2>` | `Field::Float("matrix").tensor({Extent::Dynamic, 2})` | Owning row-major tensor using the existing tensor reader. |
| `std::map<std::string, double>` | `Field::Map("weights", Field::Float(no_name).min(0.0))` | String-keyed map; `std::unordered_map` is also supported. |
| `TableValue` or `Config` | `Field::Table("options", options_schema)` | A normalized table, including defaults supplied by its schema. |
| Domain type or container of domain types | `Field::Table(...)`, `.array()`, or `Field::Map(...)` | Existing domain conversion methods or an explicit child binding. |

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
constraints are also enforced. As with `Config::get_tensor`, dimensions that cannot
be observed after an empty dimension are returned as zero. The containing C++ type
must initialize any `Tensor` or `Config` members itself to be default-constructible,
as shown above for `matrix`, or provide a custom construction callback.

Conversion errors such as a fixed-array length mismatch or scalar range overflow
throw `tiny_schema::Error`. Table schemas are applied before assignment, so nested
defaults and validation also work for arrays and maps of tables.

### Using existing domain conversion methods

The `Entry` type in the previous section already defines `from_config()` and
`to_config()`. It can be a member or property in another binding:

```cpp
struct Settings
{
    Entry entry{1};
};

auto settings = bind<Settings>()
    .field(Field::Table("entry", Entry::schema()), &Settings::entry);

Config saved = settings.to_config(Settings{Entry{7}});
Settings restored = settings.from_config(saved);
```

The member's C++ type selects `Config::get_single<Entry>()` when loading and
`to_value(entry)` when saving. An explicit getter/setter pair uses the same
conversion path. Declare the child's schema in `Field::Table`: the library does
not look up `Entry::schema()` implicitly. The child need not have a default
constructor if the parent initializes it itself.

### Domain classes without schema methods

Pass a child record binding explicitly when a type has no tiny_schema methods.
The class can have private data and require constructor arguments:

```cpp
class Position
{
   public:
    Position(double x, double y) : x_(x), y_(y) {}
    double x() const { return x_; }
    double y() const { return y_; }

   private:
    double x_, y_;
};

auto position = bind<Position>()
    .field(Field::Float("x").min(0.0), &Position::x)
    .field(Field::Float("y").min(0.0), &Position::y)
    .construct([](const Config& config) {
        return Position{config.get_single<double>("x"), config.get_single<double>("y")};
    });

struct Particle
{
    Position origin{0.0, 0.0};
};

auto particle = bind<Particle>()
    .field(Field::Table("origin", position.schema()), &Particle::origin, position);

Config saved = particle.to_config(Particle{Position{2.0, 3.0}});
Particle restored = particle.from_config(saved);
```

`Position` has no conversion methods and is not default-constructible; its explicit
construction callback handles loading. The `Particle` binding owns its child
binding, so the original `position` binding can go out of scope. Both loading and
saving validate the nested schema and reject negative coordinates in this example.

For private properties, supply a getter, setter, and child binding instead:

```cpp
// Given const Position& Body::position() const and void Body::set_position(Position):
auto body = bind<Body>()
    .field(Field::Table("position", position.schema()),
           &Body::position, &Body::set_position, position);
```

The same child binding can convert arrays and maps of the domain type, including
mixed nesting. Each domain object uses its own binding's constructor, so the
element type need not be default-constructible:

```cpp
struct Scene
{
    std::vector<Position> points;
    std::map<std::string, Position> landmarks;
};

auto scene = bind<Scene>()
    .field(Field::Table("points", position.schema()).array(), &Scene::points, position)
    .field(Field::Map("landmarks", position.schema()), &Scene::landmarks, position);
```

For types with existing `from_config()` / `to_config()` methods, omit the child
binding: automatic conversion recursively calls those methods at the domain leaves.

### Custom construction and migration

Domain values need not be represented as tables. A getter/setter pair can project
a unit or identifier wrapper to a scalar, with the conversion written explicitly:

```cpp
// Measurement::distance is a Distance wrapper with value() and Distance(double).
auto measurement = bind<Measurement>()
    .field(Field::Float("distance").min(0.0),
           [](const Measurement& m) { return m.distance.value(); },
           [](Measurement& m, double value) { m.distance = Distance{value}; });
```

`.construct(callback)` replaces automatic field assignment. It receives a validated
`Config` and must return `T`. Use it for immutable or non-default-constructible
parents and for conversions not covered by automatic member assignment. Ordinary
getters can serialize all values supported by `to_value`, including containers.
The owning container types listed above support automatic loading. Other storage
representations can use custom construction with `get_array`, `get_map`, or the
appropriate config API.

Existing `T::schema()`, `T::from_config()`, and `T::to_config()` methods can delegate
to a binding. Existing TOML loaders, writers, and `Config` factory overloads remain
available; bindings do not register types or alter those interfaces.

## Compile-time helpers

The scalar-kind helpers `raw_single_to_kind`, `single_kind_to_str`, `is_same_kind`,
and `is_numeric_kind` support constant evaluation, as do `Extent` construction
and tensor element-count and stride calculations. `Tensor` construction, accessors,
and indexing can also be used inside a constant expression:

```cpp
static_assert([] {
    const Tensor<int, 2> tensor({2, 2}, {1, 2, 3, 4});
    return tensor(1, 0) == 3;
}());
```

Under C++20, the tensor's vector allocation must be released within the same
constant evaluation, as in this example. Bounds errors and arithmetic overflow
still throw at runtime; evaluating those error paths in a constant expression
fails compilation. Schema construction and config validation remain runtime operations.

## Constructing values

`to_value` converts ordinary C++ values into `Value`. `make_table` creates a
`TableValue` from named entries, and `make_table_value` creates a table already
wrapped in a `Value` for nesting. `make_array` accepts a `std::vector`, `std::array`, or `std::span`:

```cpp
const auto table = make_table({
    {"kind", "constant"},
    {"value", 1.0},
    {"shape", std::array{3, 3}},
    {"output", make_table_value({{"file", "trajectory.xyz"}})}});
const auto samples = make_array(std::vector<double>{1.0, 2.0});
const double buffer[]{1.0, 2.0, 3.0, 4.0};
const auto slice = make_array(std::span{buffer}.subspan(1, 2));
const auto from_pointer = make_array(std::span{buffer + 1, std::size_t{2}});
```

Use `make_array(size, getter)` to read elements through an index:

```cpp
const auto squares = make_array(4, [](std::size_t index) {
    return index * index;
});
// Produces [0, 1, 4, 9].
```

The getter receives a `std::size_t` index, once per element from zero to
`size - 1`, in order. Each result is converted with `to_value`, so it may be a
scalar, table, nested container, or serializable object. Values are built directly
without an intermediate buffer. Stateful and move-only callables are invoked as
lvalues without copying them. A zero size produces an empty array without calling
the getter. Exceptions from the getter or conversion propagate to the caller.

Conversion accepts `Value`, `Scalar`, `TableValue`, `Config`, scalar C++ values,
and objects providing `Config to_config() const`. It recurses through:

- `std::vector<T>`, `std::array<T, N>`, and `std::span<T, Extent>`;
- `std::map<std::string, T>` and `std::unordered_map<std::string, T>`.

These containers can be mixed and nested. Each object's `to_config()` supplies
its mapping, validation, and defaults; no container loop is needed in the caller.
Spans support mutable or const elements and fixed or dynamic extents. Conversion
copies their elements into owned values; the result does not retain the span.
Converting a `Config` copies its normalized values. Empty arrays remain arrays,
and empty maps remain tables. Map iteration order is not retained.

### Serializing tensors

`make_tensor(buffer_span, shape)` copies a contiguous row-major buffer into nested
array values. Supply `make_tensor(buffer_span, shape, strides)` for other layouts:

```cpp
const double buffer[]{1, 2, 3, 0, 4, 5, 6, 0}; // Padded rows
const auto matrix = make_tensor(
    std::span{buffer},
    std::array<std::size_t, 2>{2, 3},
    std::array<std::size_t, 2>{4, 1});
// Produces [[1, 2, 3], [4, 5, 6]].
const auto table = make_table({{"matrix", matrix}});
```

Shape and strides are `std::array<std::size_t, Rank>`, with positive rank.
Strides are measured in elements, not bytes. Nonnegative strides support padded,
column-major, transposed, and subsampled layouts; zero strides repeat elements.
Negative strides are not supported. Use `buffer_span.subspan(offset)` to select a
starting offset. The helpers check element-count and offset overflow and ensure
all accessed elements lie inside the span. Extra buffer elements are ignored.

For sources accessed through logical indices, use `make_tensor(shape, getter)`.
For example, separate row allocations do not need to form a contiguous buffer:

```cpp
const std::vector<std::vector<double>> rows{{1, 2, 3}, {4, 5, 6}};
const auto matrix = make_tensor(
    std::array<std::size_t, 2>{2, 3},
    [&](const std::array<std::size_t, 2>& indices) {
        return rows[indices[0]][indices[1]];
    });
// Produces [[1, 2, 3], [4, 5, 6]].
```

The getter receives `const std::array<std::size_t, Rank>&` and returns the scalar
at those indices. It is called once per element in row-major order (last index
varies fastest), and each result is converted with `to_value`. Nested values are
built directly without an intermediate flat buffer or assumptions about storage,
strides, or padding. Stateful and move-only callables are invoked as lvalues
without copying them. The getter must not retain the indices reference.
Zero-sized dimensions produce the same empty arrays as the span overloads and
never invoke the getter. Element-count overflow is checked before invoking it;
exceptions from the getter or scalar conversion propagate to the caller.

`to_value(tensor)` and `make_table({{"matrix", tensor}})` also accept the library's
own `Tensor<T, Rank>`, including inside containers. Its stored element count must
match its shape. All conversions produce owned nested values without retaining
buffer pointers or layout metadata.

Zero extents produce empty arrays without reading the buffer. Nested arrays
cannot preserve dimensions after an empty dimension: shape `{0, 3}` becomes `[]`
and reads back with shape `{0, 0}`.

## TOML I/O

The TOML-facing helpers live in `tiny_schema::toml`. The underlying toml++
types and parser remain in the global `::toml` namespace.

### Loading

| Helper | Result |
| --- | --- |
| `tiny_schema::toml::from_file(filename)` | Parse a file into a `TableValue`, without schema validation. |
| `tiny_schema::toml::to_raw_parameters(table)` | Convert a `toml::table` to a `TableValue`. |
| `tiny_schema::toml::load<T>(filename)` | Parse, validate using `T::schema()`, and construct `T`. |

For TOML already in memory:

```cpp
const auto raw = tiny_schema::toml::to_raw_parameters(::toml::parse("steps = 1000"));
const Config config(raw, {Field::Int("steps").min(1)}, "input text");
```

For another input format, implement a parser that produces `TableValue`, then
use the same schema and validation API.

### Writing

The output helpers accept a `TableValue`, a `Config`, or an object providing
`Config to_config() const`:

| Helper | Result |
| --- | --- |
| `tiny_schema::toml::to_table(values)` | An independent `toml::table` to inspect or modify. |
| `tiny_schema::toml::to_string(values)` | A formatted TOML string. |
| `tiny_schema::toml::write_file(values, filename)` | Create or overwrite a file; throw on open, write, or close failure. |

Writing raw values does not perform schema validation. Writing a `Config`
includes its normalized values and defaults, including those in nested tables.
Writing a domain object calls its `to_config()` first.

All supported shapes can be written: scalars, nested arrays, tables, arrays of
tables, and maps. Scalar types and array order are preserved. Comments, original
formatting, and original table-key order are not retained.

File writing finishes serialization and any `to_config()` validation before
opening the destination. Conversion or validation failures therefore leave an
existing file untouched. Writing does not create parent directories and is not
atomic: an I/O failure may leave a partial file. File errors include the filename
and retain the underlying exception as a nested cause.

## Errors

Library failures use `tiny_schema::Error`, derived from `std::runtime_error`.
`Config` construction includes its complete validation chain in `Error::what()`.
File operations, typed loading, and domain conversion can wrap underlying
exceptions; `format_error` prints the full chain:

```cpp
try
{
    const auto config = tiny_schema::toml::load<Entry>("entry.toml");
    std::cout << config.value << '\n';
}
catch (const std::exception& error)
{
    std::cerr << format_error(error) << '\n';
}
```

Underlying TOML parser and stream exceptions remain available as nested causes
when wrapped by the file helpers. If you call `::toml::parse` yourself, it reports
its own parse exception directly.

## Archiving reproducible runs

Save the effective settings used by the numerical code, after applying any
application-level overrides or resolving automatic choices. Archive the actual
random seed, not just a request to choose one automatically.

For files that must remain useful across software releases:

- Give the application's configuration format a version. The
  [simulation example](../examples/simulation_settings.hpp) requires
  `config_version = 1` and rejects missing or unsupported versions. Changing
  field meanings or units may require a new version even if their types stay the same.
- Record the code revision/build information of the program actually running,
  alongside its settings and results. A revision copied from an old input file
  is not necessarily the current executable's revision.
- Archive external input files, or identifiers that let you retrieve their exact
  contents. Saving a filename does not save that file. Document units and how
  relative paths are resolved in the application.

These are application conventions, not special tiny_schema fields. Version
migrations should be explicit application code that transforms raw values before
validating them against the current schema. Tiny_schema does not automatically
migrate old files, save simulation state, or guarantee identical results across
different numerical libraries, hardware, or parallel execution.

## Single-header distribution

The repository maintains a generated single-header distribution at
`single_include/tiny_schema.hpp`. It expands the public umbrella header and all
project-local headers while leaving the external `<toml++/toml.hpp>` dependency
as an ordinary include.

Regenerate it after changing a modular header:

```sh
python scripts/amalgamate.py
python scripts/amalgamate.py --check
```

Install and enable the repository's pre-commit hooks:

```sh
python -m pip install pre-commit
pre-commit install
```

The pinned `clang-format` hook downloads and manages its own formatter version;
no system `clang-format` installation is required.

The hooks run `clang-format` on changed C++ files and regenerate the single
header when modular headers change. If regeneration changes the header, the
commit stops so the updated artifact can be reviewed and staged explicitly.
Run all hooks manually with `pre-commit run --all-files`. CI performs the
single-header check for contributors who do not install the hooks.

CI checks that the committed single header is current and compiles it separately
from the modular headers.

## Build and tests

The CMake interface target `tiny_schema::tiny_schema` supplies the include path,
C++20 requirement, and toml++ dependency. It reuses an existing
`tomlplusplus::tomlplusplus` target or an installed toml++ package, otherwise
fetches toml++ v3.4.0. There are no library source files to compile. Leave toml++
in its default header-only mode.

For a sibling checkout, specify a build directory when adding the library:

```cmake
add_subdirectory("../tiny_schema++" "${CMAKE_CURRENT_BINARY_DIR}/tiny_schema++")
target_link_libraries(my_app PRIVATE tiny_schema::tiny_schema)
```

Without CMake, add `include/` and the toml++ include directory to your compiler's
include paths and enable C++20. The format-independent `schema.hpp` header itself
only needs the standard library.

Build the tests and runnable simulation example from the repository root:

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_TESTS=ON -DTINY_SCHEMA_BUILD_EXAMPLES=ON
cmake --build build
ctest --test-dir build --output-on-failure
./build/tiny_schema_simulation examples/simulation.toml effective.toml
```

All three build options default to `OFF`. Tests reuse or fetch doctest v2.4.11
and cover validation, signed 64-bit boundaries, typed loading and writing,
nested round trips, the simulation example, file I/O failures, and use from
multiple translation units. `TINY_SCHEMA_BUILD_SINGLE_HEADER_TEST` compiles
the generated single-header distribution independently.

For offline builds, configure with local dependency source directories:

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_TESTS=ON \
  -DFETCHCONTENT_SOURCE_DIR_TOMLPLUSPLUS=/path/to/tomlplusplus \
  -DFETCHCONTENT_SOURCE_DIR_DOCTEST=/path/to/doctest
```

The doctest path is only needed when building tests without an installed doctest
package or target. Both paths should point to dependency source roots containing
their `CMakeLists.txt` files.
