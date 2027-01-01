# Types with their own conversion methods

For a complete program, see [Give an application type a configuration
wrapper](../examples/configuration-wrappers.md). It adds inline/file input and
path resolution around an existing binding, while the contained application
object keeps its original interface.

## Domain types

[External converters](converters.md) and [bindings](bindings.md) keep
application types independent of this library. As a convenience, types that already provide `from_config()` and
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
as the [simulation example](../../examples/simulation_settings.hpp) does.

## Domain conversion methods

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

## Configuration wrappers

The type providing these methods can be a wrapper around an existing application
object. Its `schema()` describes a configuration interface, `from_config()`
constructs the contained object, and `to_config()` chooses the saved form.
All three can reuse an existing binding. A wrapper is an ordinary domain type
for conversion purposes, so members, vectors, and maps compose without a custom
`converter<T>` specialization.

The [worked example](../examples/configuration-wrappers.md) uses `Schema::Tagged`
to accept inline fields or a file path and resolves both to the same
`MoleculeType`. It removes the wrapper's discriminator before delegating to the
payload binding and restores it when saving. The wrapper retains both the resolved value and optional source path. It saves
inline by default, or writes the retained reference when requested by the caller.

For per-call application options, provide `from_config(config, const ReadContext&)`
and/or `to_config(const WriteContext&) const`. The default converter prefers
these methods when available; the ordinary forms remain supported. Bindings and
containers forward context automatically, while custom conversion code must
forward it explicitly to child conversions. The [wrapper example](../examples/configuration-wrappers.md)
uses this to resolve paths and choose output without rebuilding the binding.
See [conversion context](conversion-context.md) for the full contract.

## Domain classes without schema methods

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
