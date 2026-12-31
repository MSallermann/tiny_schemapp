# 15. Choose different configuration types with a tag

A simulation applies a sequence of moves. A translation needs a distance; a
rotation needs an angle. Let each TOML entry select its type with a `kind` key,
and load the sequence into `std::vector<std::unique_ptr<Move>>`.

Define ordinary bindings for the two concrete types, then combine them with
`tagged<std::unique_ptr<Move>>("kind")`. The resulting binding is also an element converter,
so it works inside a vector using the same `.convert_with()` pattern as before.

## input.toml

```toml
[[moves]]
kind = "translate"
distance = 0.1

[[moves]]
kind = "rotate"
angle = 30.0
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

struct Move
{
    virtual ~Move() = default;
    virtual std::string_view description() const = 0;
};

struct Translation : Move
{
    double distance;
    std::string_view description() const override { return "translate"; }
};

struct Rotation : Move
{
    double angle;
    std::string_view description() const override { return "rotate"; }
};

struct Settings
{
    std::vector<std::unique_ptr<Move>> moves;
};

int main()
{
    using namespace tiny_schema;

    auto translation = bind<Translation>()
        .field(Field::Float("distance").greater_than(0.0), &Translation::distance);
    auto rotation = bind<Rotation>()
        .field(Field::Float("angle").greater_than(0.0).max(180.0), &Rotation::angle);

    auto moves = tagged<std::unique_ptr<Move>>("kind")
        .add_case("translate", translation)
        .add_case("rotate", rotation);

    auto binding = bind<Settings>()
        .field(Field::Table("moves", moves.schema()).array(),
               member(&Settings::moves).convert_with(moves));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        for (const auto& move : settings.moves)
            std::cout << move->description() << std::endl;
        tiny_schema::toml::write_file(settings, "effective.toml", binding);

        auto restored = tiny_schema::toml::load("effective.toml", binding);
        std::cout << "Reloaded " << restored.moves.size() << " moves" << std::endl;
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `translate`, `rotate`, and `Reloaded 2 moves`. The vector
owns a `Translation` and a `Rotation`, and reloading reconstructs those concrete
types. The saved `effective.toml` preserves their order, tags, and payloads:

```toml
[[moves]]
kind = "translate"
distance = 0.1

[[moves]]
kind = "rotate"
angle = 30.0
```

Change a tag to `"unknown"`: loading rejects it. A rotation with `angle = 200.0`
also fails, using that case's own field constraints. A translation needs
`distance`; an `angle` field cannot replace it.

The concrete bindings describe only their payload fields. The tagged binding
handles the `kind` key when reading and writing. On saving, the pointer storage
adapter uses checked casts to find the unique matching concrete type. The
`description()` method is only application behavior; it does not select the tag.
RTTI must be enabled for this adapter, and null move pointers cannot be serialized.

This example chooses owning base-class pointers. The
[next example](type-erasure.md) uses the same tagged binding API with
`AnyTransform`, `std::any`, and `std::variant` for unrelated payload types.

If you only need validated tables, `Schema::Tagged` supports the same input
selection without a C++ class hierarchy. See
[tagged schemas](../advanced/tagged.md#tagged-tables) for that form and its
discriminator defaults.

[Previous: Construct immutable objects](immutable-objects.md) ·
[Next: Choose storage for tagged configurations](type-erasure.md)
