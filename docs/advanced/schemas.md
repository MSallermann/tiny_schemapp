# Schemas and validation

## Scalar types

| Field constructor | Stored type | TOML example |
| --- | --- | --- |
| `Field::Float("temperature")` | `double` | `temperature = 300.0` |
| `Field::Int("steps")` | `std::int64_t` | `steps = 5000000000` |
| `Field::Bool("enabled")` | `bool` | `enabled = true` |
| `Field::String("file")` | `std::string` | `file = "trajectory.xyz"` |

These concrete types are strict. An integer does not satisfy a float field, and a float does
not satisfy an integer field. Their bounds and allowed values must use the
field's scalar type: `.min(0.0)` for a float, `.min(0)` for an integer.

Integer values use the full signed 64-bit range. Ordinary integer literals work
in defaults and bounds. `get<int>()` accepts values within the destination range;
use `get<std::int64_t>()` for large counts. Accessors check the destination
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

Numeric bounds and floating-point entries in `allowed_values()` must also be
finite. `schema.validate()` rejects NaN and either infinity even on an optional
field that is absent from the input. Omit a bound, or clear it with `std::nullopt`,
to leave that side unbounded.

The integer alternative of `Scalar` is `std::int64_t`. For direct variant access,
use `std::get<std::int64_t>(scalar)` or `std::holds_alternative<std::int64_t>(scalar)`.
Use `get<T>()` for checked conversion to another integer type.

### Accepting several value types

Use these declarations when a field intentionally accepts more than one type:

| Declaration | Accepted values |
| --- | --- |
| `Field::Number("limit")` | An integer or a finite floating-point number. |
| `Field::Scalar("setting")` | Any scalar: integer, finite float, boolean, or string. |
| `Field::Scalar("mode", {IntKind{}, StringKind{}})` | Only the listed scalar kinds. |
| `Field::Any("payload")` | Any raw value tree: scalar, array, or table. |

`Number` is a scalar choice accepting `IntKind{}` and `FloatKind{}`. It rejects
booleans and preserves the input kind: `1` stays an integer and `1.0` stays a float.
Its numeric bounds may use either kind, so `.min(0).max(1.5)` accepts both integer
and floating values in that range. Comparisons preserve integer precision,
including values larger than a double can represent exactly. Concrete `Int` and
`Float` declarations keep their strict bound types.

Scalar choices also preserve their input kind. An empty kind list is rejected.
`allowed_values()` compares both kind and value: allowing integer `1` does not
also allow float `1.0`. Numeric bounds require a choice containing only numeric
kinds, so they cannot be applied to unrestricted `Field::Scalar`.

These fields compose with arrays and maps through the existing API:

```cpp
const Schema flexible{
    Field::Any("default_value").optional(),
    Field::Number("min").optional(),
    Field::Number("max").optional(),
    Field::Scalar("allowed_values").array().optional(),
    Field::Map("thresholds", Field::Number(no_name).min(0))};
```

Use `get<Scalar>()` to retrieve a scalar choice without selecting its kind, or
`get<Value>()` for an arbitrary value. Inspect the variant or use a typed accessor
when the actual kind is known; validation does not make `get<double>()` accept
an integer.

`Any` copies its value unchanged, including nested tables and arrays. It applies
no child schemas or defaults, and does not check floating-point finiteness inside
that raw tree. Presence, field defaults, and outer array-length constraints still
work. Scalar bounds and allowed-value constraints do not apply to `Any`.

For reusable type descriptions, use `Type::number()`, `Type::scalar(kinds)`, and
`Type::any()`. `Number` and scalar choices share `ScalarType`; arbitrary values
use `AnyType`. Custom `Type::visit` visitors must handle these descriptors.
Export represents a choice as `{kind = "Scalar", kinds = ["Float", "Int", ...]}`
and an arbitrary value as `{kind = "Any"}`.

## Fields and shapes

`Schema` holds named `Field` definitions. Named fields must have nonempty, unique
names. A table normally rejects keys that are not declared in its schema.

| Declaration | Shape |
| --- | --- |
| `Field::Float("temperature")` | One scalar. |
| `Field::Table("output", child_schema)` | A fixed group of named fields. |
| `Field::String("labels").array()` | An ordered array of scalar values. |
| `Field::Table("entries", child_schema).array()` | An ordered array of tables. |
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

### Copying and editing schemas

An ordinary schema copy duplicates its immediate fields and callbacks, but
shares nested schemas, array element types, constrained element fields, tagged
alternatives, and named definitions. Use `deep_copy()` before changing those
nested declarations independently:

```cpp
const Schema original{
    Field::Table("output", {Field::Int("every").default_value(100)}).default_empty()};
auto customized = original.deep_copy();
customized.fields[0].m_type.get<TableType>().schema->fields[0].default_value(10);

const Config standard({}, original);
const Config frequent({}, customized);
// standard.get<Config>("output").get<int>("every") == 100
// frequent.get<Config>("output").get<int>("every") == 10
```

For a binding's exported schema, use `binding.schema().deep_copy()`.
The result owns its declaration graph independently of the source. When several
pointers share one declaration in the original, they share one cloned declaration
in the copy. Editing that clone affects those uses within the copy only.
Defaults, constraints, labels, and descriptions are copied as well.

`Schema::self` and `Schema::ref(name)` stay symbolic. They resolve in the copied
schema's namespaces, including nested `Schema::Definitions` collections. Actual
cycles through owning pointers throw `Error`; use those symbolic references to
express recursion.

Validators are copied as `std::function` objects. Captured values follow their
usual copy semantics; captured references and shared pointers can still refer to
the same application state. `deep_copy()` does not invoke validators, validate the
declarations, or expand defaults. Call `validate()` or construct a `Config` when
you want to check the edited schema.

## Field options

Chain these methods onto a field. Without a default or `.optional()`, a field
is required.

| Option | Applies to | Meaning |
| --- | --- | --- |
| `.array()` | Any field | Wrap its current type in an array; repeat to nest arrays. |
| `.array(n)` | Any field | Wrap its current type in an array with exactly `n` elements. |
| `.default_value(value)` | All shapes | Insert a value when the field is missing. For containers, supply a matching `Value`. |
| `.default_empty()` | Arrays and tables (including maps) | Default to `[]` or `{}`; child defaults and validation still apply. |
| `.optional()` | All shapes | Allow absence or explicit null without inserting a value. Cannot be combined with a default. |
| `.min(value)` | Numeric scalar leaves | Require values greater than or equal to the bound. |
| `.max(value)` | Numeric scalar leaves | Require values less than or equal to the bound. |
| `.greater_than(value)` | Numeric scalar leaves | Require values strictly greater than the bound. |
| `.less_than(value)` | Numeric scalar leaves | Require values strictly less than the bound. |
| `.allowed_values({ ... })` | Scalar leaves | Require an exact match to one of the values, including its type. |
| `.min_elements(n)` | Arrays | Require at least `n` elements in the outer array. |
| `.max_elements(n)` | Arrays | Allow at most `n` elements in the outer array. |
| `.label(text)` | All shapes | Store a descriptive label; it does not currently affect validation or error messages. |
| `.description(text)` | All shapes | Store descriptive text; it does not affect validation or error messages. |

Scalar constraints recurse through nested scalar arrays. They do not constrain
a whole table, map, or array of tables: put constraints on fields inside the
child schema instead. Array-length constraints count the outer array, not its
rows or the entries of a map. Length bounds must be nonnegative.

Wrapping a constrained `Field::Array` with `.array()` preserves the depth of its
unnamed element constraints. Bounds set on the named field itself still apply to
its new outer array. Labels and descriptions are exported when set; pass
`std::nullopt` to either metadata setter to remove it.

Numeric comparisons are exact; no epsilon is added. Each lower-bound setter
replaces the previous lower bound, and likewise for upper bounds. For example,
`.greater_than(0.0).min(0.0)` allows zero. Pass `std::nullopt` to a bound setter
to remove that bound.

### Defaults and absence

Choose whether an omitted key is an error, stays absent, or receives a default:

| Declaration | Missing key | Explicit `Null` |
| --- | --- | --- |
| `Field::Int("n")` | Error | Error |
| `Field::Int("n").optional()` | Stays absent | Accepted |
| `Field::Int("n").default_value(5)` | Becomes `5` | Error |

These null rules apply to typed fields. `Field::Any` accepts every value, including
`Null`, independently of whether it is optional.

`.optional()` and a default are mutually exclusive, including `.default_empty()`.
A default already accepts an omitted key. Combining it with optionality would
also permit explicit null, which TOML omits when saving a table. Reloading would
then insert the default, silently changing an empty value into a populated one.
The fluent setters throw `Error` in either chaining order; `Schema::validate()`
also checks fields modified through their public members. To replace a default
with optionality, first clear it with `.default_value(std::nullopt)`, then call
`.optional()`.

Defaults are checked against the field's constraints, and nested schemas are
applied when the values are normalized. A default for an inner field does not
make its containing table optional: the table must be supplied, marked optional,
or given its own default.

For a table, `.default_empty()` is shorthand for
`.default_value(make_table_value({}))`. This allows the inner defaults to be
applied even when `output` is absent:

```cpp
const Schema schema{
    Field::Table("output", {
        Field::Int("every").min(1).default_value(100)})
        .default_empty()};
const Config config({}, schema);
const auto every = config.get<Config>("output").get<int>("every");
```

Maps can also use `.default_empty()` to supply an empty table. This does not
bypass validation: missing required child fields still fail, and a tagged table
needs an explicit default containing its discriminator to select a case.
`default_empty()` rejects an explicitly tagged table immediately. References are
resolved later: an empty default for a reference to a tagged table fails when
normalized into a `Config`. Supply an explicit discriminator in that default too.

An optional field stays absent when omitted. Use
`config.get<std::optional<T>>("name")` to read either an absent or explicitly null
value as `std::nullopt`; use `contains()` when the distinction matters.

Bindings support `std::optional<T>` members directly through the default
converter. For an optional field, an empty member writes `Null` into the output
`Config`, and TOML serialization omits that table entry. A defaulted typed field
can also map to a `std::optional<T>` member: loading an absent key populates it
with the default, but saving an empty member fails validation. See the
[optional field example](../examples/optional-fields.md) and
[optional value rules](values.md#optional-values), including how defaults interact
with absence and explicit nulls.

## Nested arrays and tensors

For a complete program with input and saved TOML, see
[Load matrices with tensor fields](../examples/tensor-fields.md).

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
const auto grid = config.get<Tensor<int, 3>>("grid");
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

Each tensor axis has one length across the entire tensor, including axes declared
with `Extent::Dynamic`. For example, all rows across all planes of a rank-three
tensor must have the same width. An ordinary `.array()` permits ragged children;
`Field::Float("batch").tensor({Extent::Dynamic, 3}).array()` describes independent
matrices whose row counts can differ. Empty axes have no children from which to
infer deeper lengths; tensor conversion reports those deeper extents as zero.

For exactly two rows of two values, use `Field::Float("matrix").tensor({2, 2})`.
Use `Field::Int("indices").tensor({2, 3})` for integer elements. The static
`Field::Tensor` factory takes the scalar kind as a separate argument. A third
extent adds a third array level. The extent list must be nonempty.

Read nested arrays with `config.get<std::vector<std::vector<T>>>(name)`.
For rectangular data, use `config.get<Tensor<T, Rank>>(name)` and access its
flattened, row-major values through `data()`.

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
    const auto start = config.get<std::int64_t>("start");
    const auto end = config.get<std::int64_t>("end");
    if (start >= end)
        throw Error("start must be less than end");
});
```

The callable receives `const Config&`; reject invalid
combinations by throwing an exception. Validators should be safe to run again,
since typed extraction or later serialization may construct another `Config`.
