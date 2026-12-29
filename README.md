# tiny_schema++

A small C++20 header-only library for configuring numerical codes and saving
their effective settings. Describe a schema, load TOML, validate inputs and apply
defaults, then write the configuration used by your program back to TOML.

Use the validated values directly or convert them into your own C++ settings
types. Schemas support nested tables, arrays, maps, tensors, and cross-field checks.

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

### An example schema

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
        return {config.get<std::int64_t>("steps"),
                config.get<double>("temperature")};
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

`tiny_schema::toml::load<T>` applies `T::schema()` before reading through `converter<T>`.
Pass an explicit schema and converter to load types without these member functions.
The writer calls `to_config()`. `make_table` handles ordinary C++ values and
recurses through containers and other objects with `to_config()`.

## Explicit bindings

Bindings keep field declarations and serialization together without registration,
macros, or reflection. Getters can be lambdas or member pointers. Bindings,
`Config::get<T>()`, and value builders share one converter interface.

```cpp
struct Point { int x, y; };

auto point_binding = tiny_schema::bind<Point>()
    .field(Field::Int("x").min(0), &Point::x)
    .field(Field::Int("y").min(0), &Point::y);

Schema schema = point_binding.schema();
Config config = point_binding.to_config(Point{1, 2});
Point point = point_binding.from_config(config);
```

Writable member bindings infer loading as well as serialization. Loading
creates `T{}` and assigns each member from its named config field, independent of
field declaration order. The C++ member type supplies the conversion type.
Supported types include scalars, `std::vector`, `std::array`, `Tensor`, string-keyed
`std::map` / `std::unordered_map`, and table values (`Config` or `TableValue`).
Containers can be nested and contain domain types. Missing optional fields retain
their default-initialized values. See the [field-shape examples](docs/reference.md#arrays-tensors-maps-and-tables).

For properties or private storage, provide a getter and setter:

```cpp
auto binding = tiny_schema::bind<Settings>()
    .field(Field::Int("count").min(1), &Settings::count, &Settings::set_count)
    .field(Field::String("label"),
           [](const Settings& s) { return s.label(); },
           [](Settings& s, std::string label) { s.set_label(std::move(label)); });
```

The getter's return type determines the value conversion. Setters receive the
object and the converted value, or can be member functions taking the value.
Loading validates the config before calling setters. As with member pointers,
automatic loading requires a default-constructible object.

Both record and tagged bindings support `.add_validator(callback)` for cross-field
checks. The callback receives `const Config&` with normalized values, and runs on
loading, saving, and direct use of the binding's schema. See
[binding validators](docs/reference.md#binding-validators) for an example.

For types without a default constructor, getter-only fields, or other member
types, supply `.construct([](const Config& config) { return T{/* ... */}; })`.
This callback replaces automatic assignment. Member declarations describe object
storage; they cannot identify the arguments of an arbitrary constructor.

Array members can be bound by index without getter lambdas:

```cpp
// Requires a default-constructible ThreeAtomFrame for automatic loading.
auto binding = tiny_schema::bind<ThreeAtomFrame>()
    .field(Field::Int("i").min(0), &ThreeAtomFrame::atoms, 0)
    .field(Field::Int("j").min(0), &ThreeAtomFrame::atoms, 1)
    .field(Field::Int("k").min(0), &ThreeAtomFrame::atoms, 2);
```

Indexed access checks bounds when loading and serializing. Both conversion directions
validate against the binding's schema. Bindings own copies of their callbacks,
which must be copyable.

Domain-valued fields can use the type's `from_config()` / `to_config()`
methods. Alternatively, pass a child binding explicitly to keep the domain type
independent of tiny_schema:

```cpp
struct Particle { Point position; };
auto particle_binding = tiny_schema::bind<Particle>()
    .field(Field::Table("position", point_binding.schema()),
           &Particle::position, point_binding);
```

For a property, use `.field(declaration, getter, setter, child_binding)`.
See [bindings and domain types](docs/reference.md#bindings-and-domain-types) for
complete examples, construction requirements, and conversion behavior.

For a polymorphic base with a virtual destructor and a `kind()` method returning
a string or string view, combine concrete record bindings:

```cpp
auto frames = tiny_schema::tagged<MoleculeFrame>("kind")
    .add_case("three_atom", three_atom_binding())
    .add_case("water_frame", water_frame_binding());

Config config(raw_values, frames.schema());
std::unique_ptr<MoleculeFrame> frame = frames.from_config(config);
Config saved = frames.to_config(*frame);
```

Concrete bindings describe only their payload. The tagged binding generates
`Schema::Tagged`, strips the discriminator before constructing the payload, and
adds it when serializing. Serialization selects a case using `kind()` and checks
the concrete type with `dynamic_cast` (RTTI must be enabled). Unknown tags and
type mismatches throw `tiny_schema::Error`.

`schema()`, `from_config()`, and `to_config()` methods can delegate to a binding
to share its field declarations and conversions with the typed TOML loader and writer.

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
`config.get<Point>("position", point_binding)` or
`.field(declaration, &Particle::position, point_binding)`. A record binding is
itself a converter; `make_converter<T>(read, write)` also creates one from lambdas.
Converters compose through nested arrays and maps.

For direct access, `config["atoms"].as_array()` and
`config["options"].as_table()` provide checked, iterable views. Views borrow the
config, which must outlive them. See [converters and views](docs/reference.md#reading-validated-values)
for the complete contract and examples.

Use `get<T>()` to select the destination type and `get<T>(name, conversion)`
to supply a local converter.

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
