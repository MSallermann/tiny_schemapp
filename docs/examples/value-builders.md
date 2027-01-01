# 20. Build values from application objects

A camera calibration tool already has a matrix and a collection of detected
image points. Save those objects as TOML, then read them back into the same
application types. This example starts with data in C++; no input file is needed.

The matrix stores its columns contiguously. The point collection stores its
`x` and `y` coordinates in separate buffers. Value builders let the application
choose a file representation for both layouts.

## When do you need a builder?

For a record whose fields map directly to members, a `RecordBinding` already
builds the table when saving. Built-in converters handle standard containers,
and `to_value(object, conversion)` uses an existing local converter or binding.
Use the builders when you need to assemble a representation yourself:

| Source or task | Tool | Result |
| --- | --- | --- |
| Several named values, possibly from different objects | `make_table({{"key", value}, ...})` | An owning `TableValue` |
| An application collection accessed by index | `make_array(count, getter)` | A `Value` containing an array |
| A multidimensional buffer or an object accessed by logical coordinates | `make_tensor(...)` | A `Value` containing nested arrays |
| A value with an existing converter, such as a `std::vector<double>` | `to_value(value)` | Its existing representation as a `Value` |

These builders produce values. Field declarations and `Config` determine which
values are valid. Here the schema requires pairs of nonnegative image
coordinates and a 3×3 camera matrix.

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <array>
#include <cstddef>
#include <iostream>
#include <span>
#include <vector>

struct Pixel
{
    double x, y;
};

class ImagePoints
{
  public:
    void append(Pixel point)
    {
        x_.push_back(point.x);
        y_.push_back(point.y);
    }

    std::size_t size() const { return x_.size(); }
    Pixel at(std::size_t i) const { return {x_.at(i), y_.at(i)}; }

  private:
    std::vector<double> x_, y_;
};

struct Matrix3
{
    std::array<double, 9> columns{};

    double& at(std::size_t row, std::size_t column)
    {
        return columns.at(column * 3 + row);
    }

    double at(std::size_t row, std::size_t column) const
    {
        return columns.at(column * 3 + row);
    }
};

int main()
{
    using namespace tiny_schema;

    auto pixel = make_converter<Pixel>(
        [](ValueView input) {
            const auto xy = input.as<std::array<double, 2>>();
            return Pixel{xy[0], xy[1]};
        },
        [](const Pixel& value) {
            return to_value(std::array{value.x, value.y});
        });

    auto matrix = make_converter<Matrix3>(
        [](ValueView input) {
            const auto rows = input.as<std::array<std::array<double, 3>, 3>>();
            Matrix3 result;
            for (std::size_t row = 0; row < 3; ++row)
                for (std::size_t column = 0; column < 3; ++column)
                    result.at(row, column) = rows[row][column];
            return result;
        },
        [](const Matrix3& value) {
            return make_tensor(std::span{value.columns},
                               std::array<std::size_t, 2>{3, 3},
                               std::array<std::size_t, 2>{1, 3});
        });

    ImagePoints points;
    points.append({10.0, 20.0});
    points.append({30.0, 40.0});
    Matrix3 intrinsics{{800.0, 0.0, 0.0,   // First column.
                        0.0, 820.0, 0.0,  // Second column.
                        320.0, 240.0, 1.0}};

    const Schema schema{
        Field::String("camera"),
        Field::Float("points").tensor({Extent::Dynamic, 2}).min(0.0),
        Field::Float("intrinsics").tensor({3, 3})};

    try
    {
        auto point_values = make_array(points.size(), [&](std::size_t i) {
            return to_value(points.at(i), pixel);
        });
        auto raw = make_table({
            {"camera", "front"},
            {"points", point_values},
            {"intrinsics", to_value(intrinsics, matrix)}});

        // Builders assemble values; this step validates them.
        const Config config(raw, schema);
        tiny_schema::toml::write_file(config, "calibration.toml");

        const Config loaded(tiny_schema::toml::from_file("calibration.toml"), schema);
        ImagePoints restored_points;
        for (auto item : loaded["points"].as_array())
            restored_points.append(item.as<Pixel>(pixel));
        const auto restored_matrix = loaded.get<Matrix3>("intrinsics", matrix);

        const auto first = restored_points.at(0);
        std::cout << restored_points.size() << " image points; first = ("
                  << first.x << ", " << first.y << ")\n";
        std::cout << "Principal point: " << restored_matrix.at(0, 2) << ' '
                  << restored_matrix.at(1, 2) << '\n';
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

Build and run with the [usual setup](../getting-started.md).

## Result

The program prints:

```text
2 image points; first = (10, 20)
Principal point: 320 240
```

The camera matrix contains focal lengths `800` and `820`, and the principal
point `(320, 240)`. Its saved representation uses rows, even though the
application stores columns. `calibration.toml` contains these values; key order
and array formatting may differ:

```toml
camera = "front"
points = [[10.0, 20.0], [30.0, 40.0]]
intrinsics = [
    [800.0, 0.0, 320.0],
    [0.0, 820.0, 240.0],
    [0.0, 0.0, 1.0],
]
```

## How the builders compose

### `make_table`: assemble named values

Each entry is converted through `to_value()`. Strings, numbers, supported
containers, and already-built `Value` objects work directly. A domain object
works directly too when it has a default `converter<T>`.

The `matrix` converter here is local, so the entry explicitly uses
`to_value(intrinsics, matrix)`. Passing `intrinsics` alone would require a default
converter for `Matrix3`; creating a local converter does not register one. The
same pattern works with a record binding: `to_value(object, binding)`.

`make_table()` returns `TableValue`, which the `Config` constructor accepts.
A converter's writer must return `Value`; for a table representation, use
`make_table_value({...})` or wrap the table as `Value{make_table({...})}`.

### `make_array`: traverse an application collection

`ImagePoints` has no container converter. The getter reads one point by index
and converts it with the local `pixel` policy. `make_array()` collects the
returned values into an array, so the result is an array of `[x, y]` pairs.

A getter can return a domain object directly if its default `converter<T>` is
available. With a local policy, return `to_value(element, policy)` as above.
For an existing `std::vector<Pixel>`, `to_value(points, pixel)` already applies
the element policy; no manual loop is needed. The
[custom container example](custom-containers.md) shows how to put the indexed
loop inside a reusable converter for the collection itself.

### `make_tensor`: preserve logical dimensions

The matrix writer supplies shape `{3, 3}` and strides `{1, 3}`. Strides count
elements: moving down one row advances one stored coefficient, while moving
right one column advances three. The builder emits nested row arrays in either
case; it does not save the storage layout.

Choose the overload that matches your application's access to its data:

| Available storage or access | Call |
| --- | --- |
| Contiguous row-major buffer | `make_tensor(buffer_span, shape)` |
| Column-major, padded, or other strided buffer | `make_tensor(buffer_span, shape, strides)` |
| Logical coordinates, such as `matrix(row, column)` | `make_tensor(shape, getter)` |

For this `Matrix3`, the writer could also use logical access:

```cpp
return make_tensor(std::array<std::size_t, 2>{3, 3},
    [&](const auto& ij) { return value.at(ij[0], ij[1]); });
```

The getter receives an index array and returns the element at that coordinate.
If the element is a domain scalar with a local converter, return
`to_value(element, conversion)`. For an already nested standard container,
`to_value()` preserves its array structure; a tensor builder is useful when the
shape or layout needs to be supplied explicitly. Converting a flat buffer with
`to_value()` alone produces a flat array.

## Ownership and validation

The builders eagerly produce owning values. Getters run during the call, and
the results retain neither getters nor references to the application buffers.
The source objects can be changed or destroyed after conversion.

They do not infer a schema or apply field constraints. The `Config(raw, schema)`
step performs that validation before writing. Change the first point to
`{-1.0, 20.0}`: construction fails at `points[0][0]` and the file is not written.
Writing `raw` directly would skip those schema checks.

See [constructing values](../advanced/values.md#constructing-values) for the full
conversion rules and [serializing tensors](../advanced/values.md#serializing-tensors)
for buffer bounds, empty dimensions, and stride details.

[Previous: Name and reuse schemas](named-definitions.md) ·
[Next: Give an application type a configuration wrapper](configuration-wrappers.md)
