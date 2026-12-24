# tiny_schema++

A small C++20 header-only library for reading and writing TOML configuration,
describing schemas, applying defaults and constraints, and extracting typed values.

## Getting started

Let's start easy. We'll set up a schema for a single number called "my_number";
its value should be between 0 and 1.

```cpp
#include <tiny_schema++/tiny_schema.hpp>

auto schema = tiny_schema::Schema{
    tiny_schema::Field::Float("my_number").min(0.0).max(1.0)
};
```

We can now validate raw parameters of type `tiny_schema::TableValue` (under the
hood, this is a `std::unordered_map<std::string, tiny_schema::Value>`) against
this schema and obtain a validated config of type `tiny_schema::Config`.


```cpp
tiny_schema::TableValue raw_params = /** obtain raw params **/;
// this will throw tiny_schema::Error if raw_params does not adhere to the schema.
auto config = tiny_schema::Config(raw_params, schema);
auto parsed_number = config.get_single<double>("my_number");
```

**But how do we obtain raw_params?**
Good question. This is the job of parsers. So far a TOML parser, based on the excellent toml++, is built in.

Assume we have a TOML file like this

```toml
# my_params.toml
my_number = 0.2
```

We would obtain the raw params as

```cpp
#include <tiny_schema++/toml.hpp>
auto raw_params = tiny_schema::file_to_raw_parameters("my_params.toml");
```

Implementing new parsers should be relatively easy. In total `include/tiny_schema++/toml.hpp` has ~150 LOC.

## Going deeper

The starting example only parsed and validated a single number.
Of course tinyschema++ is a little more powerful than that.
Use `Field` for named entries. Compose reusable schemas with `Table`, `Array`,
and `Map`.

```toml
# simulation.toml
temperature = 300.0
steps = 1000
# labels is optional; it defaults to []
positions = [[0.0, 0.0, 0.0], [1.0, 0.0, 0.0]]

[output]
file = "trajectory.xyz"
every = 100

[[moves]]
kind = "translate"
amplitude = 0.1

[presets.gentle]
kind = "translate"
amplitude = 0.01
```

```cpp
#include <tiny_schema++/tiny_schema.hpp>

#include <iostream>
#include <map>
#include <string>
#include <vector>
using namespace tiny_schema;

struct Move
{
    std::string kind;
    double amplitude;

    static Schema schema()
    {
        return {
            Field::String("kind").allowed_values({"translate", "pivot"}),
            Field::Float("amplitude").greater_than(0.0)};
    }

    static Move from_config(const Config& config)
    {
        return {config.get_single<std::string>("kind"),
                config.get_single<double>("amplitude")};
    }

    Config to_config() const
    {
        return {make_table({{"kind", kind}, {"amplitude", amplitude}}),
                schema()};
    }
};

int main()
{
    const Schema schema{
        Field::Float("temperature").greater_than(0.0),
        Field::Int("steps").min(1),
        Field::String("labels").array().default_empty(),
        Field::Float("positions").array().array().min_elements(1),
        Field::Table("output", {
            Field::String("file"),
            Field::Int("every").min(1).default_value(100)}),
        Field::Array("moves", Move::schema()).min_elements(1),
        Field::Map("presets", Move::schema())};

    const auto raw = file_to_raw_parameters("simulation.toml");
    const Config config(raw, schema, "simulation.toml");

    const auto output = config.get_table("output");
    const auto moves = config.get_array<Move>("moves");
    const auto presets = config.get_map<Move>("presets");

    std::cout << config.get_single<double>("temperature") << " K, "
              << config.get_single<int>("steps") << " steps, "
              << config.get_array<std::string>("labels").size() << " labels\n"
              << output.get_single<std::string>("file") << ", "
              << moves.size() << " move(s), "
              << presets.at("gentle").amplitude << " preset amplitude\n";

    for (const auto& row : config.at("positions").get<ArrayValue>())
        std::cout << get_array<double>(row, "positions").size()
                  << " coordinates\n";
}
```

`Move::schema()` describes and validates one move table. Once a table passes
that schema, `from_config` converts the validated `Config` into the domain type
used by the program. `to_config()` is the inverse: it turns a `Move` back into
a schema-validated `Config` ready for output. The two `get_single` calls read
the already validated fields; they do not parse TOML or apply defaults again.
Because `Move` provides `schema()` and `from_config`, `get_array<Move>` and
`get_map<Move>` can validate and construct typed `Move` objects automatically.

`labels` is absent, so it uses its empty default. `positions` is a nested scalar
array. `Table` describes fixed fields, `Array` preserves order, and `Map`
validates arbitrary names with the same `Move` schema.

### Tagged tables

`Field::Tagged` describes a table selected by a string discriminator. Its
alternatives contain payload schemas; tiny_schema++ inserts and validates the
discriminator field for each alternative and applies that alternative's
defaults:

```cpp
const auto surface = Field::Tagged(
    "surface", "kind",
    std::unordered_map<std::string, Schema>{
        {"none", Schema{}},
        {"constant", Schema{Field::Float("value")}},
        {"polynomial", Schema{Field::Float("coefficients").array()}}});
```

This keeps variant validation in the schema instead of accepting arbitrary
extra fields and validating the selected branch later.

For regular C++ values, `to_value`, `make_array`, and `make_table` construct
the format-independent representation without spelling out `Scalar`,
`ArrayValue`, and `Value` wrappers:

```cpp
const auto table = make_table({
    {"kind", "constant"},
    {"value", 1.0},
    {"shape", std::array{3, 3}}});
```

Conversion also accepts `Config` and objects providing
`Config to_config() const`. It recurses through `std::vector`, `std::array`,
`std::map<std::string, T>`, and `std::unordered_map<std::string, T>`, so nested
objects can be serialized without writing container loops:

```cpp
const std::vector<Move> moves{{"translate", 0.1}, {"pivot", 0.5}};
const std::map<std::string, Move> presets{{"gentle", {"translate", 0.01}}};

const auto table = make_table({
    {"moves", moves},
    {"presets", presets}});
```

Containers can be mixed and nested, such as a vector of maps of `Move` objects.
Each object's `to_config()` supplies its field mapping, validation, and defaults.
Converting a `Config` copies its normalized values. Array order is preserved;
map keys become table keys, whose order is not preserved.

Use `make_table_value` when the table is itself nested in a `Value`; it avoids
an explicit `Value{...}` conversion:

```cpp
const auto table_value = make_table_value({{"kind", "constant"}});
```

`Field::Tensor("value", {3, 3})` adds exact extents to nested scalar arrays.
The validated value can be read in row-major order with
`config.get_flat_array<double>("value")`.

`get_nested_array<T>` reads one level of nested scalar arrays into a
`std::vector<std::vector<T>>`. This is useful for matrix-like fields such as
exponent rows; callers can enforce a fixed row width when the domain requires
one.

```cpp
const auto exponents = get_nested_array<int>(config.at("exponents"), "exponents");
```

For TOML already in memory, use `toml_to_raw_parameters(toml::parse(text))`.
For a different input format, construct a `TableValue` and use the same
schema and validation API.

`Value` owns its nested arrays and tables. Copying a `Value`, `TableValue`, or
`Config` therefore produces an independent value tree; changing the copy does
not change the original.

## Load a domain object

If a type provides `static Schema schema()` and
`static T from_config(const Config&)`, load it directly with `load_toml<T>`:

```cpp
const auto move = load_toml<Move>("move.toml");
```

The helper parses the file, applies the schema and all defaults, then calls
`from_config`. It does not require `to_config()` or a default constructor.
It uses the filename as the root validation path. Parse, validation, and
construction failures are wrapped in `tiny_schema::Error` with the filename;
`format_error(error)` includes the underlying cause.

The lower-level `file_to_raw_parameters` and `Config` APIs remain available when
you want to inspect or modify raw values before validation.

## Write a configuration

The output helpers accept a `TableValue`, a `Config`, or an object providing
`Config to_config() const`. Using `config` and `raw` from the example above:

```cpp
// Save the effective configuration, including defaults in nested tables.
write_toml_file(config, "effective.toml");

// Or write the loaded values without inserting schema defaults.
write_toml_file(raw, "copy.toml");

// Produce text or a TOML tree for use elsewhere.
const std::string text = to_toml_string(config);
const toml::table document = to_toml(config);

// Domain objects use to_config() automatically, including its validation.
const Move move{"translate", 0.1};
write_toml_file(move, "move.toml");
const std::string move_text = to_toml_string(move);
const toml::table move_document = to_toml(move);
```

| Helper | Result |
| --- | --- |
| `to_toml(values)` | An independent `toml::table` that you can inspect or modify. |
| `to_toml_string(values)` | A formatted TOML string. |
| `write_toml_file(values, filename)` | Create or overwrite a file; throw on open, write, or close failure. |

All shapes are supported: scalars, nested arrays, tables, arrays of tables, and
maps. Scalar types and array order are preserved. Comments, original formatting,
and original table-key order are not retained. Writing raw values does not
perform schema validation; write a validated configuration to include checked
values and defaults.

File writing finishes serialization, including any `to_config()` validation,
before opening the destination. A conversion or validation failure therefore
leaves an existing file untouched. File writing does not
create parent directories and is not atomic: an I/O failure can leave a partial
file. File errors include the filename and nest the underlying exception.

## Example: numerical-code settings

The complete example in [examples/simulation_settings.hpp](examples/simulation_settings.hpp)
defines a `SimulationSettings` type with iteration count and seed, a fixed 3×3
box tensor, nested output settings, arrays and maps of moves, and an optional
initial-state filename. Its schema checks that the output interval does not
exceed the number of steps. Both loading and saving validate the settings.

The executable [examples/simulation.cpp](examples/simulation.cpp) demonstrates
the whole workflow:

```cpp
using simulation_example::SimulationSettings;
const auto settings = load_toml<SimulationSettings>("examples/simulation.toml");
write_toml_file(settings, "effective.toml");
const auto restored = load_toml<SimulationSettings>("effective.toml");
// restored == settings, including defaults and optional-field presence.
```

Build and run it from the repository root:

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_EXAMPLES=ON
cmake --build build
./build/tiny_schema_simulation examples/simulation.toml effective.toml
```

The example only handles configuration; it does not run a simulation. The tests
use the same settings definition and input file to check load/save/load equality,
default insertion, absent and present optional fields, and invalid settings.

### Archiving reproducible runs

Save the **effective settings used by the numerical code**, after applying any
application-level overrides or resolving automatic choices. In particular,
archive the actual random seed, not just a request to choose one automatically.
The example requires an explicit seed and writes all schema defaults back out.

For files that must remain useful across software releases:

- Give the application's configuration format a version. The example requires
  `config_version = 1` and rejects missing or unsupported versions. Changing field
  meanings or units may require a new version even if their types stay the same.
- Record the code revision/build information of the program actually running,
  alongside its settings and results. Do not mistake a revision copied from an
  old input file for the current executable's revision.
- Archive external input files, or record identifiers that let you retrieve the
  exact inputs. Saving a filename does not save that file's contents. Document
  units and how relative paths are resolved in the application.

These are application conventions, not special tiny_schema fields. Version
migrations, if needed, should be explicit application code that transforms raw
values before validating them against the current schema. Tiny_schema does not
automatically migrate old files, save simulation state, or guarantee identical
results across different numerical libraries, hardware, or parallel execution.

## Schema API

### Shapes at a glance

The declarations below use `Field` and the reusable `Move::schema()` from the
example.
Accessors are called on `config`.

| Shape | Meaning | Schema declaration | TOML form | Accessor |
| --- | --- | --- | --- | --- |
| Single | One scalar value | `Field::Float("temperature")` | `temperature = 300.0` | `get_single<double>("temperature")` |
| Table | Named fields, each with its own field definition | `Field::Table("output", { Field::String("file"), Field::Int("every") })` | `[output]` followed by its fields | `get_table("output")` |
| Array of scalars | An ordered sequence of one scalar type | `Field::String("labels").array()` | `labels = ["warmup", "production"]` | `get_array<std::string>("labels")` |
| Array of tables | An ordered sequence sharing one table schema | `Field::Array("moves", Move::schema())` | Repeated `[[moves]]` sections | `get_array<Move>("moves")` |
| Map | Arbitrary names whose values share one type or schema | `Field::Map("presets", Move::schema())` | `[presets.gentle]`, `[presets.large]`, etc. | `get_map<Move>("presets")` |
| Nested array | An ordered sequence of arrays | `Field::Float("positions").array().array()` | `positions = [[0.0, 0.0], [1.0, 0.0]]` | `at("positions")`, then the row helper shown above |

### Nested arrays

Call `.array()` once for each nesting level. For example, this describes an
array of rows of floats:

```cpp
const Schema schema{
    Field::Float("matrix").array().array()};

const Config config(
    TableValue{{"matrix", ArrayValue{
        ArrayValue{scalar(1.0), scalar(2.0)},
        ArrayValue{scalar(3.0), scalar(4.0)}}}},
    schema);

const auto matrix = get_nested_array<double>(config.at("matrix"), "matrix");
```

The equivalent TOML is:

```toml
matrix = [[1.0, 2.0], [3.0, 4.0]]
```

For fixed dimensions, use `Field::Tensor("matrix", {2, 2})` instead. Add a
third `.array()` for a three-dimensional array, or a third extent to `Tensor`.

`Single` has four convenient constructors: `Float`, `Int`, `Bool`, and `String`,
stored as `double`, `std::int64_t`, `bool`, and `std::string`. Scalar types are strict:
use `300.0` for a float.

`Field::Int` accepts the full signed 64-bit range. Ordinary integer literals work
in defaults and bounds, and `get_single<int>()` still works when the value fits.
Use `get_single<std::int64_t>()` for large counts or seeds. Unsigned C++ inputs
passed through `to_value` or `make_table` must not exceed `INT64_MAX`; larger
values throw rather than wrap or become floats. This does not support the full
`uint64_t` seed range: applications needing that range must choose an explicit
encoding, such as a string, and validate it themselves.

Compatibility note: the integer alternative of `Scalar` is now `std::int64_t`,
not `int`. Code using `std::get<int>(scalar)` or `std::holds_alternative<int>`
directly must use `std::int64_t` instead, or use the checked accessors.

Tables and maps both use TOML tables. A `Table` normally accepts only the field
names declared in its schema; a `Map` accepts arbitrary entry names and validates
every value against the shared type or schema. Arrays return `std::vector<T>`;
maps return `std::unordered_map<std::string, T>` and do not preserve entry order.
`get_table` returns another `Config`.

For a map of primitive floats, use
`Field::Map("weights", Type::single(FloatKind{}))` and read it with
`config.get_map<double>("weights")`. Its TOML can be `weights = { a = 0.5, b = 1.0 }`.
`Array(name, value_type)` also accepts a `Type` instead of a table schema.
Structured types such as `Move` provide `static Schema schema()` and
`static T from_config(const Config&)` for typed extraction. An optional
`Config to_config() const` method is the mirrored path for writing them.

To put constraints on primitive map entries, pass an unnamed field made with
`nullptr`:

```cpp
Field::Map("weights", Field::Float(nullptr).min(0.0).max(1.0));
Field::Array("levels", Field::Int(nullptr).min(0));
```

The unnamed field is the value specification, not a TOML key. `nullptr` is
accepted only for these map-entry and array-element specifications; ordinary
schema fields must always have names. The array form preserves element order,
while the map form accepts arbitrary keys.

### Field options

Chain these options onto a field. Without a default or `.optional()`, an entry
is required.

| Option | Applies to | Meaning |
| --- | --- | --- |
| `.array()` | Any field | Wrap its current type in an array; repeat to nest arrays. |
| `.default_value(value)` | All shapes | Use this value when the entry is missing. Defaults undergo the same validation as supplied values. For containers, supply a matching `Value`. |
| `.default_empty()` | Arrays | Use an empty array when the entry is missing; length constraints still apply. |
| `.optional()` | All shapes | Allow the entry to be absent without inserting a value. Use `contains()` before reading it. A default takes precedence if both are specified. |
| `.min(value)` | Numeric singles and arrays of numeric scalars | Require each scalar to be **greater than or equal to** the bound. |
| `.max(value)` | Numeric singles and arrays of numeric scalars | Require each scalar to be **less than or equal to** the bound. |
| `.greater_than(value)` | Numeric singles and arrays of numeric scalars | Require each scalar to be **strictly greater than** the bound. |
| `.less_than(value)` | Numeric singles and arrays of numeric scalars | Require each scalar to be **strictly less than** the bound. |
| `.allowed_values({ ... })` | Singles and arrays of scalars | Require each scalar to match one of the listed values, including its type. |
| `.min_elements(n)` | Arrays, including arrays of tables | Require at least `n` elements in the outer array. |
| `.max_elements(n)` | Arrays, including arrays of tables | Allow at most `n` elements in the outer array. |
| `.label(text)` | All shapes | Store a descriptive label; it currently has no effect on validation or error messages. |

Scalar constraints recurse through nested scalar arrays. They do not apply to a
whole table or map, or to an array of tables: put constraints on the field
fields inside the shared table schema instead. Length constraints count only
the outer array; they do not constrain row lengths or the number of map entries.

### Table schema options

These are fields on `Schema`, rather than chained field methods.
They control keys not listed in the schema's `fields`.

| Field | Default | Meaning |
| --- | --- | --- |
| `allow_extra_entries` | `false` | Reject unknown keys by default. Set to `true` to accept and retain them. |
| `extra_entry_type` | `std::nullopt` | When extra entries are allowed, validate each against this `Type`. If unset, retain extra values without schema validation. |
| `extra_entry_field` | `std::nullopt` | When set, apply this unnamed field's constraints to every extra entry. `Field::Map(name, field)` configures it for you. |

`Map` configures both fields for you: it allows arbitrary keys and gives all
entries the supplied value type or table schema.

Use `add_validator` for relationships involving more than one field. Validators
run after defaults, nested schemas, and field constraints have been applied.
The path argument identifies the table being checked, which is useful when the
same schema is nested in several places:

```cpp
Schema interval{
    Field::Int("start"),
    Field::Int("end")};
interval.add_validator([](const TableValue& values, std::string_view path) {
    const auto start = get_single<int>(values.at("start"), std::string{path} + ".start");
    const auto end = get_single<int>(values.at("end"), std::string{path} + ".end");
    if (start >= end)
        throw Error("start must be less than end");
});
```

Schema definitions are checked automatically when a `Config` is constructed.
This catches invalid defaults, duplicate or empty field names, incompatible
constraint types, and misplaced array-length constraints before input values
are normalized. Call `schema.validate()` explicitly when checking a schema
without constructing a configuration.

Numeric bounds apply to individual values, scalar leaves of arrays, and defaults
when they are used. For example, `.greater_than(0.0)` requires a strictly positive
float, and `.greater_than(0).less_than(10)` permits integers 1 through 9. Use a bound
of the same scalar type as the field (`0.0` for `Float`, `0` for `Int`).
Comparisons are exact; no epsilon is added. Each lower-bound setter replaces the
previous lower bound, and likewise for upper bounds: `.greater_than(0.0).min(0.0)`
allows zero. Pass `std::nullopt` to a bound setter to remove that bound.

Use `<tiny_schema++/schema.hpp>` for the format-independent layer alone; it only
requires the standard library. `<tiny_schema++/toml.hpp>` adds TOML conversion and
file loading and writing. `<tiny_schema++/tiny_schema.hpp>` includes both.

Failures raised by tiny_schema use `tiny_schema::Error`, which derives from
`std::runtime_error`. `Config` formats the complete validation chain into
`Error::what()` automatically. For other nested exceptions, use
`tiny_schema::format_error`:

```cpp
try {
    const tiny_schema::Config config(raw, schema, "simulation.toml");
} catch (const tiny_schema::Error& error) {
    std::cerr << error.what() << '\n';
}
```

Underlying TOML parser and stream exceptions remain available as nested
exceptions.
TOML date/time values are not supported by the raw value model.

TOML integers outside the signed 64-bit range are rejected by the parser.
Float fields and typed float map entries reject NaN and infinity, including
entries in arrays and defaults. Accessors check the destination range before
narrowing numeric values, so an otherwise valid `double` that is too large for
`float` cannot silently overflow during extraction.

## Use with CMake

```cmake
add_subdirectory(path/to/tiny_schema++)
target_link_libraries(my_app PRIVATE tiny_schema::tiny_schema)
```

For a sibling checkout, specify a build directory too:

```cmake
add_subdirectory("../tiny_schema++" "${CMAKE_CURRENT_BINARY_DIR}/tiny_schema++")
target_link_libraries(my_app PRIVATE tiny_schema::tiny_schema)
```

The interface target supplies the include directory, C++20 requirement, and
toml++ dependency. CMake reuses an existing `tomlplusplus::tomlplusplus` target
or installed toml++ package, otherwise fetches toml++ v3.4.0. There are no library
source files to compile. Leave toml++ in its default header-only mode.

Without CMake, add `include/` and the toml++ include directory to your compiler's
include paths and enable C++20.


## Tests

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Tests reuse or fetch doctest v2.4.11. The suite includes the original schema
tests, typed TOML loading and writing, signed 64-bit boundaries, round trips
through nested values and the simulation example, file I/O failures, and linking
the headers from multiple translation units.
For offline builds, point `FETCHCONTENT_SOURCE_DIR_TOMLPLUSPLUS` and
`FETCHCONTENT_SOURCE_DIR_DOCTEST` at existing dependency source directories.
