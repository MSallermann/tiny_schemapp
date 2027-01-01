# 8. Load matrices with tensor fields

Tensor fields validate nested TOML arrays independently of the C++ storage.
Here a simulation stores its box in an application `Matrix3` type and its particle
positions in `std::vector<Vec3>`. Local converters read and write those types.

The box has fixed dimensions, 3×3. The number of particles can vary, so `positions`
uses `Extent::Dynamic` for its first dimension and requires exactly three columns.
This example accepts nonnegative coordinates; `.min(0.0)` checks every coordinate.

## input.toml

```toml
box = [
    [10.0, 1.0, 0.0],
    [0.0, 10.0, 0.0],
    [0.0, 0.0, 10.0],
]
positions = [
    [1.0, 2.0, 3.0],
    [4.0, 5.0, 6.0],
]
```

Each inner array is one matrix row or one particle's `[x, y, z]` position.
Use floating-point literals such as `0.0`: `Field::Float` requires floating-point
values, including inside a tensor.

## Application types and their converters

`Matrix3` stores its coefficients by column and provides `(row, column)` access.
`Vec3` exposes named coordinates. Neither type needs tiny_schema methods.
They stand in for the matrix and vector types an application already uses.

`make_converter<T>(reader, writer)` connects a type to its array representation.
The matrix converter handles the complete 3×3 value. The vector converter handles
one three-element row; the binding applies it to every particle automatically.

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <array>
#include <cstddef>
#include <iostream>
#include <vector>

struct Matrix3
{
    std::array<double, 9> coefficients{}; // Column-major storage.

    double& operator()(std::size_t row, std::size_t column)
    {
        return coefficients[column * 3 + row];
    }

    double operator()(std::size_t row, std::size_t column) const
    {
        return coefficients[column * 3 + row];
    }
};

struct Vec3
{
    double x, y, z;
};

struct Settings
{
    Matrix3 box;
    std::vector<Vec3> positions;
};

int main()
{
    using namespace tiny_schema;

    auto matrix = make_converter<Matrix3>(
        [](ValueView input) {
            const auto rows = input.as<std::array<std::array<double, 3>, 3>>();
            Matrix3 result;
            for (std::size_t row = 0; row < 3; ++row)
                for (std::size_t column = 0; column < 3; ++column)
                    result(row, column) = rows[row][column];
            return result;
        },
        [](const Matrix3& value) {
            return make_tensor(std::array<std::size_t, 2>{3, 3},
                [&](const auto& indices) {
                    return value(indices[0], indices[1]);
                });
        });

    auto vector3 = make_converter<Vec3>(
        [](ValueView input) {
            const auto xyz = input.as<std::array<double, 3>>();
            return Vec3{xyz[0], xyz[1], xyz[2]};
        },
        [](const Vec3& value) {
            return to_value(std::array{value.x, value.y, value.z});
        });

    auto binding = bind<Settings>()
        .field(Field::Float("box").tensor({3, 3}),
               member(&Settings::box).convert_with(matrix))
        .field(Field::Float("positions").tensor({Extent::Dynamic, 3}).min(0.0),
               member(&Settings::positions).convert_with(vector3));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << "Box first row: " << settings.box(0, 0) << ' '
                  << settings.box(0, 1) << ' ' << settings.box(0, 2) << '\n';
        std::cout << settings.positions.size() << " particles\n";

        for (std::size_t i = 0; i < settings.positions.size(); ++i)
        {
            const Vec3& position = settings.positions[i];
            std::cout << "Particle " << i << ": "
                      << position.x << ' ' << position.y << ' ' << position.z << '\n';
        }

        tiny_schema::toml::write_file(settings, "effective.toml", binding);
        auto restored = tiny_schema::toml::load("effective.toml", binding);
        std::cout << "Reloaded: " << restored.positions.size() << " particles\n";
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

Build and run with the [usual setup](../getting-started.md).

## How the conversion works

The schema checks the complete tensor's shape and coordinate constraints before
member conversion. The readers then copy values into the application's types.
Their `std::array` conversions also check lengths, so the converters can be used
on their own without silently dropping extra coordinates.

For `positions`, the binding owns the outer `std::vector` conversion: it calls
`vector3` once per row and appends the resulting `Vec3`. The same converter works
for a single `Vec3` member with a `{3}` tensor field. The reader and writer only
need to describe one coordinate vector.

For `box`, the reader assigns through `Matrix3::operator()` to place each value
in the correct column. The writer uses `make_tensor(shape, getter)` to read
logical `(row, column)` coordinates and build nested arrays. It calls the getter
immediately and returns an owning value. This preserves the TOML row order even
though `Matrix3` stores columns contiguously. For an existing matrix type, adapt
these two callbacks to its construction and indexing API.

Both fields are required. The C++ members' empty or zero initialization supplies
storage for assignment; it does not provide defaults for missing TOML keys.

## Result

The program prints:

```text
Box first row: 10 1 0
2 particles
Particle 0: 1 2 3
Particle 1: 4 5 6
Reloaded: 2 particles
```

The off-diagonal `1.0` stays at `box(0, 1)` through loading, saving, and reloading.
The second particle is accessed as `settings.positions[1]`, with `.x`, `.y`, and
`.z` equal to `4.0`, `5.0`, and `6.0`.

Saving uses the converters' writers and checks the resulting values against the
same schema. `effective.toml` contains these values; the writer may put shorter
arrays on one line:

```toml
box = [
    [10.0, 1.0, 0.0],
    [0.0, 10.0, 0.0],
    [0.0, 0.0, 10.0],
]
positions = [
    [1.0, 2.0, 3.0],
    [4.0, 5.0, 6.0],
]
```

## Try invalid input

Shorten the second position to `[4.0, 5.0]`. Loading fails with an indexed error
and the expected shape:

```text
Error when loading configuration from input.toml
  caused by: positions[1]: expected 3 elements, got 2.
    Expected shape: [*, 3] (* means any length).
```

Restore the row, then change `6.0` to `-6.0`. The element constraint reports:

```text
Error when loading configuration from input.toml
  caused by: positions[1][2]: expected a value >= 0, got -6.
    Expected shape: [*, 3] (* means any length).
```

Removing a row from `box` fails its fixed 3×3 shape check. Adding more complete
rows to `positions` succeeds; `positions = []` gives an empty `std::vector<Vec3>`.
A dynamic extent permits different particle counts between files; it still
requires a rectangular tensor in each file.

## Other storage choices

Nested standard containers, such as `std::array<std::array<double, 3>, 3>` and
`std::vector<std::array<double, 3>>`, work directly with these same tensor fields.
Map their members with plain member pointers; their built-in converters handle
the nested arrays.

`tiny_schema::Tensor<double, 2>` is also available as an owning tensor with
`shape()`, indexed access, and flat row-major `data()`. Use whichever storage
fits the application. The schema declarations describe the input shape for all
of these choices.

The [value builder example](value-builders.md) combines tensor serialization
with `make_table` and `make_array`, including a matrix backed by a strided buffer.

See [tensor schemas](../advanced/schemas.md#nested-arrays-and-tensors) for higher
ranks and empty dimensions, and
[constructing tensor values](../advanced/values.md#serializing-tensors)
for writing contiguous or strided application buffers. The
[next example](custom-types.md) uses the same local-converter mechanism for a
scalar application type; [default converters](default-converters.md) shows how
to make a conversion available wherever a type appears.

[Previous: Reuse a record in lists and maps](record-collections.md) ·
[Next: Give a scalar an application type](custom-types.md)
