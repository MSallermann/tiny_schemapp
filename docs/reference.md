# tiny_schema++ reference

Start with the [README](../README.md) for a complete load–validate–save example.
This reference covers the public configuration API and its behavior in more detail.
Unless shown otherwise, C++ snippets use `<tiny_schema++/tiny_schema.hpp>` and
`using namespace tiny_schema;`. Add the standard headers for the C++ types you use.

- [Headers and value model](#headers-and-value-model)
- [Scalar types](#scalar-types)
- [Fields and shapes](#fields-and-shapes)
- [Recursive schemas](#recursive-schemas)
- [Reading recursive values](#reading-recursive-values)
- [Schema export](#schema-export)
- [Field options](#field-options)
- [Nested arrays and tensors](#nested-arrays-and-tensors)
- [Constrained array and map entries](#constrained-array-and-map-entries)
- [Tagged tables](#tagged-tables)
- [Schema options](#schema-options)
- [Cross-field validation](#cross-field-validation)
- [Reading validated values](#reading-validated-values)
- [Custom converters and containers](#custom-converters-and-containers)
- [Composing custom containers with element converters](#composing-custom-containers-with-element-converters)
- [Domain types](#domain-types)
- [Bindings and domain types](#bindings-and-domain-types)
- [Recursive record bindings](#recursive-record-bindings)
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

### Namespace boundaries

| Namespace | Purpose |
| --- | --- |
| `tiny_schema` | Public schemas, values, views, configurations, bindings, converters, and value builders. |
| `tiny_schema::toml` | Public TOML table conversion, file loading, formatting, and writing. |
| `tiny_schema::detail` | Internal schema checks, normalization, diagnostics, and converter detection. |
| `tiny_schema::toml::detail` | Internal TOML node traversal. |

Application code uses the first two namespaces. Customize conversion by specializing
`tiny_schema::converter<T>` or passing a converter created with
`tiny_schema::make_converter<T>`; neither requires using `detail`.
See [custom converters and containers](#custom-converters-and-containers) for
complete adapters and their use in bindings.

The `impl/` headers split implementation by responsibility. Public declarations live
there too, so a header's location does not determine API visibility: its namespace
does. Include one of the public headers above. Names under `detail` are implementation
helpers and are not application extension points.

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

## Recursive schemas

Use `Schema::self` when a child table follows the schema containing its field:

```cpp
const Schema node{
    Field::Int("value"),
    Field::Array("children", Schema::self).default_empty(),
    Field::Table("next", Schema::self).optional()};

const Config tree(make_table({
    {"value", 1},
    {"children", ArrayValue{make_table_value({{"value", 2}})}},
    {"next", make_table_value({{"value", 3}})}}), node);
```

Each child receives the same field checks, defaults, and cross-field validators.
Errors include the complete path, such as `children[0].value`. Empty child arrays
and absent optional tables terminate branches. `Schema::validate()` rejects
unavoidable self recursion before any input is processed. This includes required
self tables and required arrays whose every dimension must be nonempty (through
exact lengths or `.min_elements()`). An empty dimension can terminate a nested
array. Defaults take precedence over `.optional()`, so a self table with a default
still has no stopping point. These checks also apply to nested schemas and each
tagged alternative. `Config` invokes them automatically before normalizing input.

```cpp
const Schema impossible{Field::Table("next", Schema::self)};
impossible.validate();  // throws Error: requires infinite recursion through schema references
```

The marker is stored without an owning pointer. Copying or moving a schema keeps
its self references relative to that schema. Array wrappers preserve the scope;
an explicit nested schema establishes a new scope. Within a tagged alternative,
`self` refers to that alternative's payload schema, including its inserted
discriminator field, rather than selecting among the other alternatives.

`Field::Table("children", Schema::self).array()` is equivalent to the array
factory above. For low-level type composition, use `Type::table(Schema::self)`.
An extra-entry type resolves `self` against its owning schema too; the implicit
schema created by `Field::Map` therefore establishes a new scope.

Defaults must also terminate. For example, a self table defaulting to `{}` would
keep inserting another copy of that default. Definition validation checks default
expansion without constructing a configuration or running callbacks. Repeated
expansion of the same field's default along a branch throws `Error`, even if an
explicit input could override the offending default. Finite defaults and reuse
of a default in separate sibling branches are allowed. A runtime guard remains
in place as well. This termination check does not evaluate arbitrary validator
callbacks or replace the usual type and constraint checks on default contents.

`export_schema(node)` represents each reference as a type with `kind = "Self"`,
so recursive definitions remain finite when exported. `exported_schema_schema()`
accepts this marker. Both self and named references use the `RefType` descriptor:
an absent `name` means self. Custom `Type::visit` visitors must handle `RefType`
in addition to the existing scalar, array, table, and tagged types.

For mutually recursive schemas, declare a named collection and choose its root:

```cpp
const auto expression = Schema::Definitions("expression", {
    {"expression", Schema::Tagged("kind", {
        {"number", Schema{Field::Int("value")}},
        {"negate", Schema{Field::Table("operand", Schema::ref("expression"))}}
    })}
});
```

`Schema::ref(name)` works with `Field::Table`, `Field::Array`, `Field::Map`, and
`Type::table`. References can point forward or back to any member of the
collection. Ordinary nested schemas inherit the collection; a nested
`Schema::Definitions` establishes an independent namespace. The collection owns
its schemas, while references store only names, so copies and moves are safe and
recursion creates no ownership cycles. The root is copied from the selected
definition; subsequent edits to the root's fields affect that outer table only.
Use `collection.definition("name")` to select another root while retaining the
collection needed to resolve its references. This returns a schema copy and
throws for an unknown name. A selected definition owning its own collection
keeps that inner namespace.

Schema copies duplicate their immediate fields and callbacks, but share nested
types, element fields, tagged alternatives, and named definitions through pointers.
Editing a shared pointee changes every schema using it. Finish building nested
definitions before sharing them, or replace a pointee with an independent schema
before editing it. `Value` and `Config` copies, in contrast, own independent trees.

Self and named references share resolution, default expansion, and definition
validation. The termination check follows the whole graph: a table needs finite
values for all required fields; a tagged schema needs a finite alternative.
Optional fields and arrays that can be empty provide stopping points. Every
declared definition must be usable, even if an input would never select it.
Unknown names, mandatory cycles, and nonterminating defaults fail `validate()`
and fail `Config` before input validation.

### Reading recursive values

After constructing `Config`, use the ordinary accessors at every depth. With
`tree` from the first example above:

```cpp
const auto children = tree.get<std::vector<Config>>("children");
const int child_value = children.front().get<int>("value");  // 2
const auto grandchildren = children.front().get<std::vector<Config>>("children");
// grandchildren is empty: the child's default has already been inserted.

if (tree.contains("next")) {
    const Config next = tree.get<Config>("next");
    const int next_value = next.get<int>("value");  // 3
}
```

These child configurations own copies of their subtrees. Reading them does not
rerun validation. Optional fields without defaults remain absent; check
`contains()` before reading them. The same accessors work for named references:
references describe validation, while the stored values are ordinary tables and
arrays. A `Config` retains the normalized values, not the schema or its definitions.

Use borrowed views to traverse a tree without copying each subtree:

```cpp
int sum_node(TableView node)
{
    int total = node["value"].as<int>();
    for (auto child : node["children"].as_array())
        total += sum_node(child.as_table());
    if (node.contains("next"))
        total += sum_node(node["next"].as_table());
    return total;
}

int total = tree.get<int>("value");
for (auto child : tree["children"].as_array())
    total += sum_node(child.as_table());
if (tree.contains("next"))
    total += sum_node(tree["next"].as_table());
// total == 6
```

Keep `tree` alive while using its views. To construct recursive C++ objects,
use [recursive record bindings](#recursive-record-bindings).

## Schema export

`export_schema(schema)` returns an owning `TableValue` describing the declarations.
It includes fields, types, defaults, constraints, labels, descriptions, tagged
alternatives, and named definitions. Optional metadata is omitted when unset.
The result can be inspected with `Config` or written with the ordinary TOML helpers.

Every exported schema table, including nested schemas and named definitions,
contains `format_version`. Its supported value is
`exported_schema_format_version` (currently `1`). `exported_schema_schema()` rejects
missing or unsupported versions at any depth; it does not migrate older formats.

```cpp
const Schema source{
    Field::Int("steps").min(1).label("Steps").description("Number of simulation steps.")};
source.validate();
const auto meta = exported_schema_schema();
const Config exported(export_schema(source), meta);
const Config exported_meta(export_schema(meta), meta);
```

The exporter does not call `schema.validate()` or run validators. Runtime validator
callbacks are omitted because they have no portable value representation. An export
therefore describes declarative constraints, but does not preserve the complete
behavior of a schema with callbacks. There is no schema importer.

The export schema checks the representation's structure: required keys, scalar
kinds, supported type tags, versions, and recursive containers. It does not check
dependent schema semantics, such as a default matching its declared type, a named
reference resolving, or a declaration terminating. Call `source.validate()` to
check the original declaration; table defaults receive full child validation when
applied to a `Config`.

`exported_schema_schema()` uses four named definitions: `schema`, `field`, `type`,
and `tagged`. An array type's `element_type` refers to `type`, a table type's `schema`
refers to `schema`, and `array_element_field` uses `self`. `Field::Any` describes
defaults, `Field::Number` describes bounds, and an array of `Field::Scalar`
describes allowed values. No custom validators implement this recursion.
Each factory call constructs an independent graph; editing one result does not
affect later calls. Ordinary copies of a returned schema still share nested pointers.

Named references export as `{kind = "Ref", name = "..."}`. Collections export
their named schemas in a `definitions` table. Self retains `{kind = "Self"}`;
neither reference unfolds its target during export.

### Rendering an export as HTML

The repository includes a dependency-free Python renderer for inspecting an
export in a browser. Write the exported value with the TOML helper and render
the resulting file:

```bash
python scripts/render_schema.py schema.toml --output schema.html
```

The renderer also accepts JSON. `Self` and named `Ref` types remain symbolic;
named references link to their definition rather than expanding recursively.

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
const auto every = config.get<Config>("output").get<int>("every");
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
const auto kind = frame.get<std::string>("kind");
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
validation. Read the resulting table with `config.get<Config>("surface")`.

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
    const auto start = config.get<std::int64_t>("start");
    const auto end = config.get<std::int64_t>("end");
    if (start >= end)
        throw Error("start must be less than end");
});
```

The callable receives `const Config&`; reject invalid
combinations by throwing an exception. Validators should be safe to run again,
since typed extraction or later serialization may construct another `Config`.

## Reading validated values

Use `config.get<T>(name)` to choose the destination type, or `config[name]` to
inspect a borrowed value. Both use the same converters as binding fields.

| Method | Result |
| --- | --- |
| `get<T>(name)` | An owning value of `T`, using `converter<T>`. |
| `get<T>(name, conversion)` | An owning value using an explicit converter. |
| `operator[](name)` | A checked, borrowed `ValueView`. |
| `contains(name)` | Whether a field is present after defaults have been applied. |
| `at(name)`, `values()` | Low-level access to stored `Value` and `TableValue` objects. |

Defaults support scalars, `std::vector`, `std::array`, string-keyed `std::map` and
`std::unordered_map`, `Tensor<T, Rank>`, `Value`, `Scalar`, and `Config`.
Arrays and maps compose recursively. Standard containers are optional destination
types, not a requirement for application storage. Add another destination with a
[custom converter](#custom-converters-and-containers):

```cpp
auto steps = config.get<int>("steps");
auto samples = config.get<std::vector<double>>("samples");
auto matrix = config.get<Tensor<double, 2>>("matrix");
auto atoms = config.get<AtomList>("atoms"); // Application-provided converter.
```

Use `std::string` when reading strings. `get<Config>(name)` returns an owning
child configuration containing its normalized values, including defaults.

For raw values, use `ValueView(value, path).as<T>()`. This uses the same converters
without applying a schema or its defaults. The source value must outlive the view.

### Borrowed value views

Views provide checked access and iteration without exposing storage containers:

```cpp
for (auto value : config["samples"].as_array())
    consume(value.as<double>());

for (auto [key, value] : config["weights"].as_table())
    consume_weight(key, value.as<double>());

auto count = config["output"].as_table()["every"].as<int>();
```

`ValueView::as<T>(conversion)` uses the same contract as `Config::get<T>`.
`ArrayView` has `size()`, `empty()`, checked `at(index)` / `operator[]`, and
iteration. `TableView` additionally has `contains(key)`; iteration yields
`{key, value}` entries. Missing keys, wrong shapes, bounds errors, and scalar
conversion failures throw `Error` with path context. `ValueView::value()` exposes
the underlying `const Value&` when low-level interoperability is needed.

Views, their iterators, and table keys borrow the source `Value` or `Config`.
Keep that owner alive and do not replace its storage while using them. Creating
a view directly from a temporary `Value`, or indexing a temporary `Config`, is
rejected. Converter results should own their data; do not retain these views.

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

Consuming a configuration with `std::move(config).values()` transfers its owned
`TableValue`. Calling `values()` on a live lvalue borrows the table instead.

## Custom converters and containers

Converters connect the schema's values to application types. A destination can
be a domain object, a container with its own storage API, or a third-party matrix.
The converter chooses how to construct and populate it. `Field` and `Schema`
describe the serialized representation independently of that choice.

| Need | Extension |
| --- | --- |
| Map a record's named fields | `bind<T>()`, which is itself a converter. |
| Define a local representation or capture construction parameters | `make_converter<T>(read, write)` or a converter object passed explicitly. |
| Use the same representation by default wherever `T` appears | A specialization of `tiny_schema::converter<T>`, defined before first use. |

The same converter serves `Config::get<T>()`, `ValueView::as<T>()`,
`to_value(value, conversion)`, and binding mappings with `.convert_with(conversion)`.
An external converter keeps the application type independent of tiny_schema.
It may construct a non-default-constructible or move-only result.

### External and local converters

A bidirectional converter provides two const operations: `read(ValueView) -> T` and
`write(const T&) -> Value`. Return types must match exactly. You can check both
signatures with `ValueConverterFor<Conversion, T>`; the concept does not check
schema compatibility or round-trip behavior. Reads only require `read()` and
writes only require `write()`.

Here is a complete application-owned container and its default converter.
The container exposes insertion and indexed access; the converter supplies the
array representation. Include `<cstddef>` and `<stdexcept>`:

```cpp
class AtomList
{
   public:
    void append(int atom)
    {
        if (count_ == 4) throw std::length_error("At most four atoms fit");
        atoms_[count_++] = atom;
    }
    std::size_t size() const { return count_; }
    int at(std::size_t index) const
    {
        if (index >= count_) throw std::out_of_range("Atom index");
        return atoms_[index];
    }

   private:
    int atoms_[4]{};
    std::size_t count_ = 0;
};

template <>
struct tiny_schema::converter<AtomList>
{
    AtomList read(tiny_schema::ValueView view) const
    {
        AtomList atoms;
        for (auto item : view.as_array()) atoms.append(item.as<int>());
        return atoms;
    }

    tiny_schema::Value write(const AtomList& atoms) const
    {
        return tiny_schema::make_array(atoms.size(),
            [&](std::size_t i) { return atoms.at(i); });
    }
};

static_assert(ValueConverterFor<tiny_schema::converter<AtomList>, AtomList>);
```

Declare the specialization in a shared header before first use. It supplies
`config.get<AtomList>("atoms")`, `view.as<AtomList>()`, `to_value(atoms)`,
`make_table({{"atoms", atoms}})`, and ordinary binding fields:

```cpp
struct Frame { AtomList atoms; };
auto frame = bind<Frame>().field(
    Field::Int("atoms").min(0).array().max_elements(4), &Frame::atoms);

auto loaded = tiny_schema::toml::load("frame.toml", frame);
Config saved = frame.to_config(loaded);
AtomList atoms = saved.get<AtomList>("atoms");
Frame restored = frame.from_config(saved);
```

The matching `frame.toml` is:

```toml
atoms = [1, 4, 7]
```

The schema checks nonnegative IDs and the array length before constructing the
container. `append()` also enforces capacity when the converter is used directly
on a raw value. A custom type does not need iterators, `push_back()`, schema
methods, or inheritance; its converter can use whichever operations it exposes.
Built-in containers of this type, such as `std::vector<AtomList>`, automatically
use the specialization for each element.

Use a local converter when one type needs another representation. A converter
object can be written directly, or assembled with `make_converter<T>(read, write)`:

```cpp
struct Point { double x, y; };
auto point = make_converter<Point>(
    [](ValueView view) {
        auto table = view.as_table();
        return Point{table["x"].as<double>(), table["y"].as<double>()};
    },
    [](const Point& p) { return make_table_value({{"x", p.x}, {"y", p.y}}); });

Point p = config.get<Point>("position", point);
Value saved = to_value(p, point);

struct Particle { Point position; };
auto particle = bind<Particle>().field(
    Field::Table("position", {Field::Float("x"), Field::Float("y")}),
    member(&Particle::position).convert_with(point));
```

Use `.field(field, property(getter, setter).convert_with(conversion))` for properties.
Local converters are owned by the binding and must be copyable. A local converter
for the complete destination type takes precedence; otherwise it is applied
recursively to the elements of vectors, fixed arrays, and string-keyed maps. The same rule applies
to `get<T>`, `as<T>`, and `to_value(value, conversion)`.

A record binding implements this contract for its value type; a tagged binding
implements it for `std::unique_ptr<Base>`. Pass either wherever a converter is
accepted, including nested containers. Tagged writes reject null pointers. No
separate child-binding conversion mechanism exists. Defaults for
containers also use each element's default converter. Tensor defaults support
scalar elements; use a converter for the whole application tensor for other
representations.

Converters do not infer schemas. `Config` applies its explicit schema before
extraction, and bindings validate their own schema on both conversion directions.
Reading directly from a raw `ValueView` performs conversion checks only.

`make_converter` stores its callbacks by value, and both must be callable through
a const reference. Callbacks can capture construction parameters, an element
binding, or application services. Captured references must outlive the converter
and any binding that copies it. `get<T>()`, `as<T>()`, and `to_value()` borrow an
explicit converter for the call and also accept noncopyable converter objects.
Binding mappings own their policies, so those policies must be copyable.

Readers borrow the input view and should return owning application values.
Use the view's checked accessors to preserve locations in conversion errors;
`ValueView::as<T>()` wraps other reader failures with the current path. A converter
receives one selected value. For a member that depends on sibling fields, use
[config-aware member loading](#config-aware-member-loading).

The public `schema.hpp` header includes the converter contract and callable
adapters from [`impl/value_converters.hpp`](../include/tiny_schema++/impl/value_converters.hpp)
and the supplied implementations from
[`impl/default_value_converters.hpp`](../include/tiny_schema++/impl/default_value_converters.hpp).

### Composing custom containers with element converters

There are two independent choices: how to construct the container and how to
convert each element. The supplied vector, fixed-array, and map converters handle
their traversal automatically. For another container, write that traversal and
delegate elements with `item.as<Element>(conversion)` and
`to_value(element, conversion)`.

This application helper works for default-constructible containers exposing
`value_type`, `push_back`, and iteration, including `std::deque` and `std::list`.
It owns copies of the element policy. Other container APIs can use the same
pattern with their own insertion and traversal methods:

```cpp
template <class Container, class ElementConversion>
auto sequence_converter(ElementConversion conversion)
{
    using Element = typename Container::value_type;
    return make_converter<Container>(
        [conversion](ValueView view) {
            Container result;
            for (auto item : view.as_array())
                result.push_back(item.template as<Element>(conversion));
            return result;
        },
        [conversion](const Container& values) {
            ArrayValue result;
            for (const auto& value : values)
                result.push_back(to_value(value, conversion));
            return Value{std::move(result)};
        });
}
```

Use the `Point` type and local `point` converter from above. Include `<deque>`:

```cpp
using Points = std::deque<Point>;
auto points = sequence_converter<Points>(point);

struct Track { Points points; };
auto track = bind<Track>().field(
    Field::Table("points", {Field::Float("x"), Field::Float("y")}).array(),
    member(&Track::points).convert_with(points));

auto loaded = tiny_schema::toml::load("track.toml", track);
Config saved = track.to_config(loaded);
Points restored = saved.get<Points>("points", points);
```

The matching `track.toml` is:

```toml
[[points]]
x = 1.0
y = 2.0

[[points]]
x = 3.0
y = 4.0
```

`points` converts the complete deque; its callbacks use `point` for each element.
The helper also accepts a record binding or another container converter as its
element policy. Empty sequences need no special case. Element reads use borrowed
views, preserving array-index paths in diagnostics, and `push_back` can accept
move-only results.

The resulting converter composes inside the supplied containers too:

```cpp
using Groups = std::map<std::string, Points>;
Groups groups{{"first", loaded.points}};
Value encoded = to_value(groups, points);
Groups restored_groups = ValueView(encoded).as<Groups>(points);
```

A generic `converter<Container<T>>` specialization can alternatively provide
`read(ValueView, const ElementConversion&) -> Container<T>` and
`write(const Container<T>&, const ElementConversion&) -> Value`. These overloads
let `get<Container<T>>(name, element_conversion)` and `.convert_with(element_conversion)`
pass the element policy into the specialization. Supply one-argument operations
as well, or default the policy argument, for the default-converter path. Constrain
each operation to the element conversions it supports. A converter for the complete
container takes precedence over this element-policy route.

### Constructing application objects

A local converter can construct objects that the application does not own or cannot
modify. Its reader receives the selected value; table readers can obtain an owning
child `Config` with `view.as<Config>()`:

```cpp
auto coordinates = make_converter<std::unique_ptr<Coordinate>>(
    [](ValueView view) {
        const auto child = view.as<Config>();
        return std::make_unique<Coordinate>(child.get<int>("i"), child.get<int>("j"));
    },
    [](const std::unique_ptr<Coordinate>& coordinate) {
        return make_table_value({{"i", coordinate->i()}, {"j", coordinate->j()}});
    });

auto coordinate = config.get<std::unique_ptr<Coordinate>>("coordinate", coordinates);
auto list = config.get<std::vector<std::unique_ptr<Coordinate>>>("coordinates", coordinates);
auto named = config.get<std::map<std::string, std::unique_ptr<Coordinate>>>(
    "named_coordinates", coordinates);
```

The same element converter composes through arrays and maps. Results may be
move-only. Arrays preserve order; maps preserve keys. Empty collections do not
invoke the element converter. Conversion failures retain the field, array-index,
or map-key context in `format_error()`.

For application matrices, a reader can use `view.as<Tensor<double, 2>>()` and
construct the result from its shape and row-major data. The tensor converter
checks rank, rectangularity, scalar kind, and destination range.

### Validation during conversion

Declare child constraints in the parent schema to check them when constructing
`Config`. Reading a child with `get<Config>()` preserves normalized values without
rerunning validators. The default converter for types with `T::from_config()`
does not implicitly apply `T::schema()`.

Bindings validate their declared schema when reading and writing. A custom
converter can apply another schema explicitly inside its reader:

```cpp
auto particles = make_converter<Particle>(
    [schema](ValueView view) {
        const auto child = view.as<Config>();
        const Config checked(child.values(), schema, std::string{view.path()});
        return Particle::from_config(checked);
    },
    [](const Particle& particle) { return to_value(particle.to_config()); });
auto particle = config.get<Particle>("particle", particles);
```

Validation runs before construction and leaves the source values unchanged.
Passing the view's path preserves the full child location in validation errors.

## Domain types

External converters and bindings keep application types independent of this library
(see above). As a convenience, types that already provide `from_config()` and
`to_config()` have a default converter. A type may also provide a schema for
the typed TOML loader:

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
        return {config.get<std::int64_t>("value")};
    }

    Config to_config() const
    {
        return {make_table({{"value", value}}), schema()};
    }
};
```

`tiny_schema::toml::load<T>(filename)` validates with `T::schema()` and reads
through `converter<T>`. The default domain converter calls `T::from_config()`.
Use `load<T>(filename, schema, conversion)` to supply an explicit schema and
local converter for an unmodified application type. The filename is the root
diagnostic path. Neither a default constructor nor a writer is required.

`config.get<T>(name)` and containers of `T` use this default converter to call
`T::from_config` on normalized child tables. Reading requires only `from_config`;
it does not apply `T::schema()` implicitly. Supply an explicit schema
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

const auto entry = config.get<Entry>("entry");
const auto entries = config.get<std::vector<Entry>>("entries");
const auto presets = config.get<std::unordered_map<std::string, Entry>>("presets");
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

### Recursive record bindings

For self recursion, declare the recursive field and map its member normally:

```cpp
struct TreeNode
{
    int value = 0;
    std::vector<TreeNode> children;
};

const auto mapping = bind<TreeNode>()
    .field(Field::Int("value").min(0), &TreeNode::value)
    .field(Field::Array("children", Schema::self).default_empty(), &TreeNode::children);

const Value raw = make_table_value({
    {"value", 1},
    {"children", ArrayValue{make_table_value({{"value", 2}})}}});
const TreeNode root = mapping.read(ValueView(raw));
// root.children.front().value == 2; its children vector is empty.

const Config saved = mapping.to_config(root);
const TreeNode restored = mapping.from_config(saved);
const auto children = saved.get<std::vector<TreeNode>>("children", mapping);
```

When a member has no default converter, the binding supplies its own record
conversion. This composes through supported vectors, fixed arrays, and maps,
including nested containers. Getter/setter fields support the same fallback.
An available default converter or a `convert_with()` policy takes precedence.
No global registration occurs, so standalone `get<TreeNode>()` still needs the
binding as its converter. Copies and moves use the receiving binding, without
retaining a pointer to the original object.

`Schema::self` still controls validation, independently of C++ conversion. For
example, `Field::Map("children", Schema::self)` makes self refer to the map's
implicit schema. Use a named node reference when a map's values should follow
the enclosing node's schema.

Both reading and writing validate the recursive schema. With automatic member
assignment, self recursion through vectors and fixed arrays validates each node
once per operation. Reading
constructs those children from borrowed views of already-normalized values;
writing gathers their values before validating the complete tree. This also works
inside tagged payloads: self children retain their case's discriminator in saved
values. The selected payload's root discriminator is removed before construction.

The optimization applies only when the reference resolves to the current binding's
schema. Different child schemas, named definition copies, explicit converters, and
default converters enforce their own contracts independently and can revisit
descendants. An `.initialize()` callback receives an owning `Config` for each node;
recursive initialization copies normalized subtrees without rerunning validators.
A custom `construct()` callback also receives an owning `Config`; copying subtrees
and any explicit conversions in that callback have their usual cost.
`read(ValueView(raw))` avoids a separate input `Config` validation. Use borrowed
views when only traversing normalized values.

An optional recursive table needs an application representation and a converter
for it. `.optional()` permits an absent key and preserves the member's initial
value when reading. It does not define null-pointer conversion or omit an empty
member when writing: bindings invoke every getter. Use a custom conversion or
writer to represent an optional link; there are no default `std::optional<T>` or
general smart-pointer converters.

#### Named definitions and mutual recursion

Supply the existing schema to `bind<T>(schema)` and map its fields by name.
The binding keeps that schema's definitions and uses the same reference resolver
and termination checks as `Config`. It checks the complete schema immediately,
so unresolved names and mandatory recursion fail before any values are read.
Duplicate field mappings and unknown field names also fail immediately.
Mapping order may differ from declaration order. Unmapped fields still validate;
when saving, unmapped required fields need defaults because only mapped getters
supply values. Passing a new `Field` adds a new declaration; it cannot overwrite
an existing field.

Different C++ record types need their respective converters. `defer_converter<T>`
accepts a function returning a converter or binding, and calls it only when a
value is read or written. This avoids reentering binding initialization and
removes the need for a handwritten forwarding converter:

```cpp
struct Leaf;
struct Branch
{
    std::string label;
    std::vector<Leaf> leaves;
};
struct Leaf
{
    int weight = 0;
    std::vector<Branch> branches;
};

const Schema& forest_schema()
{
    static const auto schema = Schema::Definitions("branch", {
        {"branch", Schema{Field::String("label"),
                          Field::Array("leaves", Schema::ref("leaf")).default_empty()}},
        {"leaf", Schema{Field::Int("weight").min(0),
                        Field::Array("branches", Schema::ref("branch")).default_empty()}}
    });
    return schema;
}

const RecordBinding<Branch>& branch_binding();
const RecordBinding<Leaf>& leaf_binding();

const RecordBinding<Branch>& branch_binding()
{
    static const auto binding = bind<Branch>(forest_schema())
        .field("label", &Branch::label)
        .field("leaves", member(&Branch::leaves).convert_with(defer_converter<Leaf>(leaf_binding)));
    return binding;
}

const RecordBinding<Leaf>& leaf_binding()
{
    static const auto binding = bind<Leaf>(forest_schema().definition("leaf"))
        .field("weight", &Leaf::weight)
        .field("branches", member(&Leaf::branches).convert_with(defer_converter<Branch>(branch_binding)));
    return binding;
}
```

Each binding initializes without calling the other one. Use the same `read`,
`from_config`, and `to_config` operations as for the self-recursive example:

```cpp
const Branch root{"root", {Leaf{2, {Branch{"child", {}}}}}};
const Config saved = branch_binding().to_config(root);
const Branch restored = branch_binding().from_config(saved);
// restored.leaves.front().branches.front().label == "child"
```

The deferred factory is owned by value. Captured references must outlive the
converter, and the factory must return a completed converter when called.
It follows the ordinary converter contract, including container composition and
validation by the selected binding; it adds no reference registry or schema types.
`bind<T>(schema)` accepts field-based table roots. Tagged roots still use a tagged
binding or a custom converter.

### Binding validators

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

### Config-aware member loading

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

### Arrays, tensors, maps, and tables

The C++ member or getter type determines the conversion. `Field` defines
the schema explicitly; a C++ container does not infer a field's constraints.
Both direct member pointers and getter/setter pairs support these shapes.
[Custom converters and containers](#custom-converters-and-containers) extend this
list to application storage types; the converter determines which serialized
shape to declare.

| C++ field type | Schema declaration | Conversion |
| --- | --- | --- |
| `std::vector<int>` | `Field::Int("items").array()` | Dynamic array; empty arrays are supported. |
| `std::array<int, 3>` | `Field::Int("axes").array(3)` | Fixed array; loading checks the C++ extent even if the schema omits it. |
| `std::vector<std::array<int, 2>>` | `Field::Int("pairs").array(2).array()` | Recursive conversion of nested containers. |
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

### Domain conversion methods

The `Entry` type defines `from_config()` and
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

The member's C++ type selects `converter<Entry>` for loading and saving. An explicit getter/setter pair uses the same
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
    .field(Field::Float("x").min(0.0), property(&Position::x))
    .field(Field::Float("y").min(0.0), property(&Position::y))
    .construct([](const Config& config) {
        return Position{config.get<double>("x"), config.get<double>("y")};
    });

struct Particle
{
    Position origin{0.0, 0.0};
};

auto particle = bind<Particle>()
    .field(Field::Table("origin", position.schema()), member(&Particle::origin).convert_with(position));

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
           property(&Body::position, &Body::set_position).convert_with(position));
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
    .field(Field::Table("points", position.schema()).array(), member(&Scene::points).convert_with(position))
    .field(Field::Map("landmarks", position.schema()), member(&Scene::landmarks).convert_with(position));
```

For types with `from_config()` / `to_config()` methods, omit the child
binding: automatic conversion recursively calls those methods at the domain leaves.

### Custom construction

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
wrapped in a `Value` for nesting. Existing containers are converted with `to_value`:

```cpp
const auto table = make_table({
    {"kind", "constant"},
    {"value", 1.0},
    {"shape", std::array{3, 3}},
    {"output", make_table_value({{"file", "trajectory.xyz"}})}});
const auto samples = to_value(std::vector<double>{1.0, 2.0});
const double buffer[]{1.0, 2.0, 3.0, 4.0};
const auto slice = to_value(std::span{buffer}.subspan(1, 2));
const auto from_pointer = to_value(std::span{buffer + 1, std::size_t{2}});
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

`to_value(value)` calls `converter<T>::write(value)`. The default implementations
live in `default_value_converters.hpp`; applications can specialize `converter<T>`
or pass a local converter to `to_value(value, conversion)`. See
[custom converters and containers](#custom-converters-and-containers) for adapters
that use these builders to write application-owned storage.

Conversion accepts `Value`, `Scalar`, `TableValue`, `Config`, scalar C++ values,
and types with an external `converter<T>`. Objects providing `Config to_config() const`
are supported by the default converter. Conversion recurses through:

- `std::vector<T>`, `std::array<T, N>`, and `std::span<T, Extent>`;
- `std::map<std::string, T>` and `std::unordered_map<std::string, T>`.

These containers can be mixed and nested. Each element uses its default converter;
no container loop is needed in the caller. A domain object's `to_config()` can
supply its mapping, validation, and defaults through the default converter.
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
| `tiny_schema::toml::load(filename, binding)` | Parse and validate through a record or tagged binding; infer the result type. |
| `tiny_schema::toml::load<T>(filename)` | Parse, validate using `T::schema()`, and read through `converter<T>`. |
| `tiny_schema::toml::load<T>(filename, schema, conversion)` | Parse, validate with an explicit schema, and use a local converter. |

Use `load(filename, binding)` when a binding supplies the complete input contract.
Its root validators run once during loading. The overload accepting an explicit
schema and converter enforces both contracts independently; they may differ.
Nested child bindings likewise check their own schemas, which can differ from
the enclosing field declarations.

For TOML already in memory:

```cpp
const auto raw = tiny_schema::toml::to_raw_parameters(::toml::parse("steps = 1000"));
const Config config(raw, {Field::Int("steps").min(1)}, "input text");
```

For another input format, implement a parser that produces `TableValue`, then
use the same schema and validation API.

### Writing

The output helpers use default or explicit converters and require a table at the
root. They accept `TableValue`, `Config`, and application types with a table-producing
converter:

| Helper | Result |
| --- | --- |
| `tiny_schema::toml::to_table(values)` | An independent `toml::table` to inspect or modify. |
| `tiny_schema::toml::to_string(values)` | A formatted TOML string. |
| `tiny_schema::toml::write_file(values, filename)` | Create or overwrite a file; throw on open, write, or close failure. |

Writing raw values does not perform schema validation. Writing a `Config`
includes its normalized values and defaults, including those in nested tables.
Writing a domain object uses `converter<T>`, including external specializations.
The default domain converter uses `to_config()` when available. Supply a local
converter with `to_table(value, conversion)`, `to_string(value, conversion)`, or
`write_file(value, filename, conversion)`.

All supported shapes can be written: scalars, nested arrays, tables, arrays of
tables, and maps. Scalar types and array order are preserved. Comments, original
formatting, and original table-key order are not retained.

File writing finishes conversion and any converter validation before
opening the destination. Conversion or validation failures therefore leave an
existing file untouched. Writing does not create parent directories and is not
atomic: an I/O failure may leave a partial file. File errors include the filename
and retain the underlying exception as a nested cause.

## Errors

Library failures use `tiny_schema::Error`, derived from `std::runtime_error`.
`Config` and bindings collect independent schema-validation failures before throwing
one exception. Each type, bound, or shape diagnostic begins with the failing value's
path, followed by the expected and received value or size. Array indices are zero-based. Literal keys
containing dots or brackets are quoted, for example `groups["water.model"].positions[1]`.

When several values fail validation, the report includes each failure:

```text
Configuration validation failed (3 errors):
  simulation.steps: expected a value >= 1, got 0.
  simulation.positions[0]: expected 3 elements, got 2.
    Expected shape: [*, 3] (* means any length).
  simulation.positions[1][0]: expected a floating-point number, got "bad" (string).
    Expected shape: [*, 3] (* means any length).
```

Reports follow field declaration order and array index order; map and extra keys
are sorted. A missing table or a value of the wrong type produces one diagnostic
for that branch, while sibling validation continues. Shape mismatches still allow
checking the supplied elements. Invalid discriminators skip the unknown payload.

Cross-field validators run only when their table's fields and children have passed
validation, including inserted defaults. Every callback on that table runs, even
after another callback rejects it. A failure in a child skips its parent's validators;
valid sibling tables still run theirs. Invalid schema declarations fail immediately.
Bindings construct application objects only after their schema validation succeeds;
application construction failures and direct converter reads stop at their first
failure.

Automatic binding assignments retain the full input path in conversion errors,
including recursive children and tagged payloads. A custom constructor receives a
`Config` with relative field paths; its exception is nested under the containing
record's input location when invoked through `read()`.

A single failure is reported directly. A short row in
`Field::Float("positions").tensor({Extent::Dynamic, 3})` produces:

```text
positions[1]: expected 3 elements, got 2.
  Expected shape: [*, 3] (* means any length).
```

An inconsistent dimension in a tensor with dynamic extents identifies the first
array that established that dimension's length:

```text
grid[1][0]: expected 2 elements to match grid[0][0], got 3.
  Arrays along this dimension must have the same length.
  Expected shape: [*, *, *] (* means any length).
```

Shape context describes the declaration, not an inferred shape for ragged input.
Explicit extents take precedence over lengths inferred from sibling arrays.
Scalar failures show the offending value, such as
`weights[1][1]: expected a value >= 0, got -0.5.` Strings are escaped and long text
is abbreviated; arrays and tables are summarized by size. Numeric previews preserve
small bounds, such as `1e-08`, without rounding them to zero.

`Config` construction includes the complete validation report in `Error::what()`.
File operations keep the filename as separate context. Exceptions from application
converters and cross-field validators retain their cause and the relevant value or
table location. Use `format_error` to print the full report:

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

Underlying TOML parser and stream exceptions are included as nested causes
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
C++20 requirement, and toml++ dependency. CMake also writes
`compile_commands.json` to the build directory by default. It contains the
resolved include paths and compile-time definitions used by each target, so
clangd can use the same commands as the build. Point clangd at that directory
with `--compile-commands-dir=build`, or link `build/compile_commands.json` into
the repository root if your editor expects it there. Set
`-DTINY_SCHEMA_EXPORT_COMPILE_COMMANDS=OFF` to disable this export.

The target reuses an existing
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

Build options default to `OFF`. Tests reuse or fetch doctest v2.4.11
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

### Randomized and fuzz tests

The normal test suite replays `tests/fuzz_corpus` and runs 3,000 reproducible
generated cases. A failure reports the fixed random seed and trial number; rerunning
the test reproduces it. These tests run on GCC, Clang, and MSVC without a fuzzing
runtime.

The properties check:

- Integer tensor acceptance, shape, row-major contents, and round trips for ranks 1–4,
  including empty axes, fixed/dynamic extents, wrong types, and ragged input.
  A separate breadth-first reference checks complete tensor levels independently
  of the library's validation and conversion helpers.
- Default insertion and normalization idempotence for nested tables, arrays,
  maps, and tagged schemas; input values must remain unchanged.
- Identical results and diagnostics after changing table insertion order.
- Complete, ordered error aggregation and the execution/skipping of validators.
- Self and named recursion with varying reference graphs, descendant defaults
  checked against an independent breadth-first model, and invalid descendant values.
- Required-reference and default-expansion cycles, with and without a stopping point,
  plus missing references. Recursive record and tagged bindings must round-trip
  their trees and preserve inserted discriminators.

The generator mixes known-valid inputs, mutations of valid inputs, and arbitrary
value trees. Arbitrary subtrees are bounded to 128 nodes and five container levels;
generated tensors have ranks 1–4 and extents from zero to three. Recursive trees
have at most 128 tables and six child edges per branch; generated collections have
one to five definitions. Coverage targets the format-independent validation,
conversion, and binding APIs. This adds evidence of correctness within those bounds.

For coverage-guided fuzzing, use Unix Clang with its libFuzzer and compiler-rt
runtimes installed (on Ubuntu: `clang` and `libclang-rt-dev`):

```sh
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ \
  -DTINY_SCHEMA_BUILD_FUZZER=ON
cmake --build build-fuzz --parallel 2
ctest --test-dir build-fuzz --output-on-failure
./build-fuzz/tiny_schema_fuzz_validation build-fuzz/fuzz_corpus \
  -max_total_time=60 -max_len=512 -timeout=5 -artifact_prefix=build-fuzz/
```

The target runs the same properties with AddressSanitizer and UndefinedBehaviorSanitizer;
sanitizer failures stop execution. CMake copies the seed corpus into the build
directory, where libFuzzer saves inputs that exercise new paths. CTest runs a
bounded 1,000-run smoke test. CI additionally runs a 30-second fuzzing session and
uploads failing inputs as `fuzz-reproducers` artifacts. The fuzz target does not
require doctest and its compiler flags do not affect applications linking the library.

On a crash or property failure, replay the saved input directly:

```sh
./build-fuzz/tiny_schema_fuzz_validation build-fuzz/crash-INPUT_ID
```

The bytes encode generator choices, not TOML. After fixing a failure, add its
reproducer to `tests/fuzz_corpus` so the normal test suite also checks it. See the
[LLVM libFuzzer documentation](https://llvm.org/docs/LibFuzzer.html) for corpus
management and crash minimization.
