# tiny_schema++

A small C++20 header-only library for configuring numerical codes and saving
their effective settings. Bind named fields to your C++ types, load TOML with
validation and defaults, then save the settings used by your program.

Bindings define the schema and conversion together, without macros, reflection,
or registration. They support nested tables, arrays, maps, tensors, and cross-field
checks, and require no changes to your settings types.

[API reference](docs/reference.md) · [Complete simulation example](examples/simulation.cpp)

The public API lives in `tiny_schema`; TOML I/O lives in `tiny_schema::toml`.
Namespaces named `detail` contain implementation helpers. See
[namespace boundaries](docs/reference.md#namespace-boundaries) for the code layout
and conversion customization points.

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

#### Single header

There is also a generated single header version of the library, including the TOML parsing and serialization, under `single_include/tiny_schema.hpp`.

### Bind your settings

Compose bindings for ordinary C++ types. Here a simulation has nested output
settings, a 3×3 box matrix, and named moves. Each binding defines both the input
contract and conversion to and from the corresponding object.

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <array>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>

using namespace tiny_schema;

struct Output { std::string file; std::int64_t every; };
struct Move { std::string kind; double amplitude; };
struct Settings
{
    std::int64_t steps;
    double temperature;
    std::array<std::array<double, 3>, 3> box;
    Output output;
    std::map<std::string, Move> moves;
};

int main()
{
    auto output = bind<Output>()
        .field(Field::String("file").default_value("trajectory.xyz"), &Output::file)
        .field(Field::Int("every").min(1).default_value(100), &Output::every);

    auto move = bind<Move>()
        .field(Field::String("kind").allowed_values({"translate", "rotate"}), &Move::kind)
        .field(Field::Float("amplitude").greater_than(0.0), &Move::amplitude);

    auto settings_binding = bind<Settings>()
        .field(Field::Int("steps").min(1), &Settings::steps)
        .field(Field::Float("temperature").greater_than(0.0).default_value(300.0),
               &Settings::temperature)
        .field(Field::Float("box").tensor({3, 3}), &Settings::box)
        .field(Field::Table("output", output.schema()), &Settings::output, output)
        .field(Field::Map("moves", move.schema()), &Settings::moves, move)
        .add_validator([](const Config& config) {
            if (config.get<Config>("output").get<std::int64_t>("every") >
                config.get<std::int64_t>("steps"))
                throw Error("output.every must not exceed steps");
        });

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", settings_binding);

        // Ordinary C++ objects, ready for the simulation.
        settings.moves.at("gentle").amplitude *= 0.5;
        tiny_schema::toml::write_file(settings, "effective.toml", settings_binding);
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

With this `input.toml`:

```toml
steps = 1000
box = [[10.0, 0.0, 0.0], [0.0, 10.0, 0.0], [0.0, 0.0, 15.0]]

[output]
every = 50

[moves.gentle]
kind = "translate"
amplitude = 0.1

[moves.reorient]
kind = "rotate"
amplitude = 0.2
```

The `move` binding converts every entry in the map; `output` handles the nested
object. The matrix must be exactly 3×3, move kinds are restricted, and amplitudes
must be positive. The validator checks the output interval against the step count.
Loading supplies the omitted temperature and output filename. Saving validates the
modified objects and writes all fields, including defaults.

The structs need no library-specific methods. Field names map directly to members,
independently of declaration order. The same binding provides `schema()`,
`from_config(config)`, and `to_config(value)` for use without TOML.

### Other object layouts

Member bindings construct `T{}` and assign the declared members. Missing optional
fields retain their initial values. For other object layouts, bindings support:

- **Properties:** `.field(declaration, getter, setter)` reads and writes through
  member functions or lambdas.
- **Indexed members:** `.field(declaration, &Frame::atoms, index)` binds one array
  element, checking its bounds.
- **Custom construction:** `.construct(factory)` receives a validated `Config`
  and replaces automatic member assignment.

Fields use the same converters as `Config::get<T>()` and value builders. See
[bindings and domain types](docs/reference.md#bindings-and-domain-types) for
complete examples and [field shapes](docs/reference.md#arrays-tensors-maps-and-tables)
for container conversion. An existing schema can be mapped without repeating its
declarations: `bind<T>(schema).field("name", &T::member)`.

The following examples use the same header and `using namespace tiny_schema;`.

## Polymorphic bindings

A tagged binding selects a concrete type from a discriminator such as `kind`.
This standalone example defines two move types with different payloads and
round-trips both through a base-class pointer:

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cassert>
#include <memory>
#include <string_view>

using namespace tiny_schema;

struct Move
{
    virtual ~Move() = default;
    virtual std::string_view kind() const = 0;
};

struct Translation : Move
{
    double distance;
    std::string_view kind() const override { return "translate"; }
};

struct Rotation : Move
{
    double angle;
    std::string_view kind() const override { return "rotate"; }
};

int main()
{
    auto translation = bind<Translation>()
        .field(Field::Float("distance").greater_than(0.0), &Translation::distance);
    auto rotation = bind<Rotation>()
        .field(Field::Float("angle").greater_than(0.0).max(180.0), &Rotation::angle);

    auto moves = tagged<Move>("kind")
        .add_case("translate", translation)
        .add_case("rotate", rotation);

    // Each tag selects its own payload schema and concrete C++ type.
    for (const auto& raw : {
             make_table({{"kind", "translate"}, {"distance", 0.1}}),
             make_table({{"kind", "rotate"}, {"angle", 30.0}})})
    {
        Config config(raw, moves.schema());
        std::unique_ptr<Move> move = moves.from_config(config);

        Config saved = moves.to_config(*move);
        assert(saved.get<std::string>("kind") == move->kind());
        auto restored = moves.from_config(saved);
        assert(restored->kind() == move->kind());
    }
}
```

The corresponding TOML payloads are `kind = "translate"` with `distance = 0.1`,
or `kind = "rotate"` with `angle = 30.0`. Each case validates its own fields.

Concrete bindings describe only their payload. The tagged binding generates
`Schema::Tagged`, strips the discriminator before constructing the payload, and
adds it when serializing. Serialization selects a case using `kind()` and checks
the concrete type with `dynamic_cast` (RTTI must be enabled). Unknown tags and
type mismatches throw `tiny_schema::Error`.

Types can also provide `schema()`, `from_config()`, and `to_config()` methods
that delegate to a binding. The default domain converter uses those methods;
see [domain types](docs/reference.md#domain-types).

## Choose your own storage

`config.get<T>(name)` reads into the type your application uses. Standard
containers are defaults, not required storage types. To adapt a domain type
without modifying it, specialize `tiny_schema::converter<T>` with two operations:

```cpp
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

auto atoms = config.get<AtomList>("atoms");
```

Here `AtomList` is an application type with `append`, `size`, and `at`; it needs
no tiny_schema methods or standard container storage. The same converter works
in `.field(Field::Int("atoms").array(), &Frame::atoms)` and `make_table`.

For a local representation, pass a converter explicitly:
`config.get<Output>("output", output)` or
`.field(declaration, &Settings::output, output)`. A record binding is
itself a converter; `make_converter<T>(read, write)` also creates one from lambdas.
Converters compose through nested arrays and maps.

For direct access, `config["atoms"].as_array()` and
`config["options"].as_table()` provide checked, iterable views. Views borrow the
config, which must outlive them. See [converters and views](docs/reference.md#reading-validated-values)
for the complete contract and examples.

Use `get<T>()` to select the destination type and `get<T>(name, conversion)`
to supply a local converter.

## Use schemas directly

Use `Schema` and `Config` directly when you want validated values without
constructing a settings object. The same field declarations describe the input
contract:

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

schema.add_validator([](const Config& config) {
    const auto steps = config.get<std::int64_t>("steps");
    const auto output = config.get<Config>("output");
    const auto every = output.get<std::int64_t>("every");
    if (every > steps)
        throw Error("output.every must not exceed steps");
});

const Config config(tiny_schema::toml::from_file("input.toml"), schema, "input.toml");
const auto box = config.get<Tensor<double, 2>>("box");
const auto output = config.get<Config>("output");
std::cout << "Using " << config.get<std::int64_t>("steps")
          << " steps and output interval "
          << output.get<std::int64_t>("every") << " with a "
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
with `get<YourType>()`.

## Nested settings

Each example below shows an independent schema and matching TOML. Read the
values from a `Config` constructed with that schema, as shown above.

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
const auto output = config.get<Config>("output");
const auto file = output.get<std::string>("file");
```

### Arrays: an ordered sequence

```cpp
const Schema schema{
    Field::Float("temperatures").array().min_elements(1)};
```

```toml
temperatures = [280.0, 300.0, 320.0]
```

Read this as a `std::vector<double>` with `config.get<std::vector<double>>("temperatures")`.

### Maps: arbitrary names with a shared value specification

```cpp
const Schema schema{
    Field::Map("weights", Field::Float(no_name).min(0.0).max(1.0))};
```

```toml
weights = { translate = 0.75, rotate = 0.25 }
```

Read it with `config.get<std::unordered_map<std::string, double>>("weights")`, which returns a
`std::unordered_map<std::string, double>`. The `no_name` field describes each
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
const auto matrix = config.get<Tensor<double, 2>>("matrix");
const auto value = matrix(1, 0);  // 3.0
const auto rows = matrix.shape()[0];
```

`Extent::Dynamic` accepts any length in that dimension; numeric extents enforce
exact lengths. Both forms require rectangular data. `matrix.data()` returns the
underlying row-major `std::vector<double>`. Add another tensor extent and use
`get<Tensor<double, 3>>()` for a 3D array, for example `tensor(1, 0, 2)`.

Arrays and maps can also contain structured settings types. See the
[domain-type examples](docs/reference.md#domain-types) and
[tagged tables](docs/reference.md#tagged-tables) for configurations with variants.

For recursive trees, use `Field::Array("children", Schema::self).default_empty()`;
for optional recursive links, use `Field::Table("next", Schema::self).optional()`.
The marker refers to the schema containing the field. See
[recursive schemas](docs/reference.md#recursive-schemas) for scope and default rules,
[reading recursive values](docs/reference.md#reading-recursive-values) for traversal,
and [recursive record bindings](docs/reference.md#recursive-record-bindings) for
loading and saving C++ trees with `bind<T>()`.
For mutual recursion, use `Schema::ref("name")` inside a `Schema::Definitions`
collection. Self and named references share the same validation and termination checks.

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
