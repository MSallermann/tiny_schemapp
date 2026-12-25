# tiny_schema++

A small C++20 header-only library for configuring numerical codes and saving
their effective settings. Describe a schema, load TOML, validate inputs and apply
defaults, then write the configuration used by your program back to TOML.

Use the validated values directly or convert them into your own C++ settings
types. Schemas support nested tables, arrays, maps, tensors, and cross-field checks.

[API reference](docs/reference.md) · [Complete simulation example](examples/simulation.cpp)

## Quick start

### Add the library

Place this repository at `external/tiny_schema++` in your project and use:

```cmake
cmake_minimum_required(VERSION 3.24)
project(simulation LANGUAGES CXX)

add_subdirectory(external/tiny_schema++)
add_executable(simulation main.cpp)
target_link_libraries(simulation PRIVATE tiny_schema::tiny_schema)
```

The target supplies C++20, the headers, and the toml++ dependency. CMake reuses
an available toml++ target or package, otherwise downloads it. See
[build details](docs/reference.md#build-and-tests) for offline builds and other layouts.

### Load, validate, and save

Create `input.toml`:

```toml
steps = 1000
# temperature is omitted; the schema supplies its default.
```

Create `main.cpp`:

```cpp
#include <tiny_schema++/tiny_schema.hpp>

#include <cstdint>
#include <iostream>

using namespace tiny_schema;

int main()
{
    try
    {
        const Schema schema{
            Field::Int("steps").min(1),
            Field::Float("temperature").greater_than(0.0).default_value(300.0)};

        const Config config(tiny_schema::toml::from_file("input.toml"), schema, "input.toml");
        const auto steps = config.get_single<std::int64_t>("steps");
        const auto temperature = config.get_single<double>("temperature");

        std::cout << steps << " steps at " << temperature << " K\n";
        tiny_schema::toml::write_file(config, "effective.toml");
    }
    catch (const std::exception& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

Build and run from your project directory:

```sh
cmake -S . -B build
cmake --build build
./build/simulation
```

`Config` rejects missing required fields, unknown keys, incorrect types, and
constraint violations. Once constructed, it contains the checked values,
including defaults. The program writes `effective.toml`:

```toml
steps = 1000
temperature = 300.0
```

Saving this effective configuration records the default you actually used,
even if that default changes in a later version of your code.

### A more representative schema

For a numerical code, the schema can describe the whole input contract in one
place:

```cpp
Schema schema{
    Field::Int("config_version").allowed_values({1}),
    Field::Int("steps").min(1),
    Field::Int("seed").min(0),
    Field::Float("temperature").greater_than(0.0).default_value(300.0),
    Field::Float("box").tensor({3, 3}),
    Field::Table("output", {
        Field::String("file").default_value("trajectory.xyz"),
        Field::Int("every").min(1).default_value(100)}),
    Field::Table("moves", {
        Field::String("kind").allowed_values({"translate", "rotate"}),
        Field::Float("amplitude").greater_than(0.0).default_value(0.1)})
        .array()
        .min_elements(1),
    Field::Map("presets", Schema{
        Field::String("kind").allowed_values({"translate", "rotate"}),
        Field::Float("amplitude").greater_than(0.0).default_value(0.1)}),
    Field::String("initial_state_file").optional()};

schema.add_validator([](const TableValue& values, std::string_view path) {
    const auto steps = get_single<std::int64_t>(values.at("steps"), path);
    const auto& output = values.at("output").get<TableValue>();
    const auto every = get_single<std::int64_t>(output.at("every"), path);
    if (every > steps)
        throw Error("output.every must not exceed steps at '" + std::string{path} + "'");
});

const Config config(tiny_schema::toml::from_file("input.toml"), schema, "input.toml");
const auto box = config.get_tensor<double, 2>("box");
const auto output = config.get_table("output");
std::cout << "Using " << config.get_single<std::int64_t>("steps")
          << " steps and output interval "
          << output.get_single<std::int64_t>("every") << " with a "
          << box.shape()[0] << "x" << box.shape()[1] << " box\n";
```

The matching TOML can contain arrays of tables and named map entries:

```toml
config_version = 1
steps = 1000
seed = 42
box = [[10.0, 0.0, 0.0], [0.0, 10.0, 0.0], [0.0, 0.0, 10.0]]

[output]
every = 100

[[moves]]
kind = "translate"
amplitude = 0.1

[presets.gentle]
kind = "translate"
amplitude = 0.01
```

The omitted temperature and output filename receive defaults, while the
optional `initial_state_file` is simply absent. The tensor accessor provides
shape-aware indexing; structured arrays and maps can be read into domain types
with `get_array<T>()` and `get_map<T>()`.

## Use your own settings type

Keep configuration handling at the boundary of your numerical code. A settings
type can provide three explicit methods: `schema()` describes its fields,
`from_config()` reads validated values, and `to_config()` validates values for saving.

Using the same headers and namespace as above:

```cpp
struct Settings
{
    std::int64_t steps;
    double temperature;

    static Schema schema()
    {
        return {
            Field::Int("steps").min(1),
            Field::Float("temperature").greater_than(0.0).default_value(300.0)};
    }

    static Settings from_config(const Config& config)
    {
        return {config.get_single<std::int64_t>("steps"),
                config.get_single<double>("temperature")};
    }

    Config to_config() const
    {
        return {make_table({{"steps", steps}, {"temperature", temperature}}), schema()};
    }
};
```

Then the application code becomes:

```cpp
const auto settings = tiny_schema::toml::load<Settings>("input.toml");
// Pass settings to your numerical code.
tiny_schema::toml::write_file(settings, "effective.toml");
```

`tiny_schema::toml::load<T>` applies `T::schema()` before calling `T::from_config()`.
The writer calls `to_config()`. `make_table` handles ordinary C++ values and
recurses through containers and other objects with `to_config()`.

## Nested settings

Each example below shows an independent schema and matching TOML. Read the
values from a `Config` constructed with that schema, just as in the quick start.

### Tables: a fixed group of fields

```cpp
const Schema schema{
    Field::Table("output", {
        Field::String("file"),
        Field::Int("every").min(1).default_value(100)})};
```

```toml
[output]
file = "trajectory.xyz"
```

Read a child configuration, then use its accessors:

```cpp
const auto output = config.get_table("output");
const auto file = output.get_single<std::string>("file");
```

### Arrays: an ordered sequence

```cpp
const Schema schema{
    Field::Float("temperatures").array().min_elements(1)};
```

```toml
temperatures = [280.0, 300.0, 320.0]
```

Read this as a `std::vector<double>` with `config.get_array<double>("temperatures")`.

### Maps: arbitrary names with a shared value specification

```cpp
const Schema schema{
    Field::Map("weights", Field::Float(nullptr).min(0.0).max(1.0))};
```

```toml
weights = { translate = 0.75, rotate = 0.25 }
```

Read it with `config.get_map<double>("weights")`, which returns a
`std::unordered_map<std::string, double>`. The `nullptr` field describes each
value; it does not introduce another TOML key.

### Nested arrays and tensors

Use the fluent `.tensor()` modifier when the value is rectangular numerical data:

```cpp
const Schema schema{
    Field::Float("matrix").tensor({Extent::Dynamic, Extent::Dynamic})};
```

```toml
matrix = [[1.0, 2.0], [3.0, 4.0]]
```

Read it with shape-aware indexing:

```cpp
const auto matrix = config.get_tensor<double, 2>("matrix");
const auto value = matrix(1, 0);  // 3.0
const auto rows = matrix.shape()[0];
```

`Extent::Dynamic` accepts any length in that dimension; numeric extents enforce
exact lengths. Both forms require rectangular data. `matrix.data()` returns the
underlying row-major `std::vector<double>`. Add another tensor extent and use
`get_tensor<double, 3>()` for a 3D array, for example `tensor(1, 0, 2)`.

Arrays and maps can also contain structured settings types. See the
[domain-type examples](docs/reference.md#domain-types) and
[tagged tables](docs/reference.md#tagged-tables) for configurations with variants.

## Important behavior

- Fields are required unless they have a default or `.optional()`. An absent
  optional field stays absent; use `config.contains("name")` before reading it.
- Types are strict: `300` is an integer, `300.0` is a float. Integers are signed
  64-bit values; narrower accessors check the destination range. Validated float
  fields reject NaN and infinity.
- Defaults and constraints apply inside nested settings too. Field bounds check
  individual values; [cross-field validators](docs/reference.md#cross-field-validation)
  check relationships such as an output interval not exceeding a step count.
- Library failures use `tiny_schema::Error`. Print `format_error(error)` to
  include nested causes and validation paths, as in the quick start.
- Saving preserves supported values and array order, not comments, formatting,
  or original table-key order. Files are overwritten, parent directories are not
  created, and writing is not atomic. See [TOML I/O](docs/reference.md#toml-io).

For reproducible runs, save settings after resolving overrides and automatic
choices, especially random seeds. Record the running code's revision and retain
the exact external inputs alongside the results. Configuration is not a
simulation checkpoint; [archiving guidance](docs/reference.md#archiving-reproducible-runs)
covers versioning and the limits of reproducibility.

## Complete example

[SimulationSettings](examples/simulation_settings.hpp) combines a large step
count and seed, a 3×3 box tensor, output settings, arrays and maps of moves, an
optional input filename, and a cross-field check. Its executable loads, saves,
and reloads the settings, checking that the reconstructed object is equal.

From this repository's root:

```sh
cmake -S . -B build -DTINY_SCHEMA_BUILD_EXAMPLES=ON
cmake --build build
./build/tiny_schema_simulation examples/simulation.toml effective.toml
```

The example handles configuration only; it does not run a simulation. The same
settings definition is covered by the [test suite](docs/reference.md#build-and-tests).
