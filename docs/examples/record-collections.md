# 7. Reuse a record in lists and maps

A simulation can write several outputs and keep named output presets. Reuse the
earlier `Output` binding for both a list and a map, instead of writing a converter
for each container.

The examples from here on focus on one part of the application at a time. Each
is a standalone program using the [same build commands](../getting-started.md).

`.convert_with(output)` applies the record binding to each element of the vector
or map. The schema still describes the shape: `.array()` for an ordered list,
and `Field::Map` for arbitrary names.

## input.toml

```toml
[[outputs]]
file = "trajectory.xyz"
every = 50

[[outputs]]
file = "restart.xyz"

[presets.preview]
file = "preview.xyz"
every = 10
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <vector>

struct Output
{
    std::string file;
    std::int64_t every;
};

struct Settings
{
    std::vector<Output> outputs;
    std::map<std::string, Output> presets;
};

int main()
{
    using namespace tiny_schema;

    auto output = bind<Output>()
        .field(Field::String("file"), &Output::file)
        .field(Field::Int("every").min(1).default_value(100), &Output::every);

    auto binding = bind<Settings>()
        .field(Field::Table("outputs", output.schema()).array(),
               member(&Settings::outputs).convert_with(output))
        .field(Field::Map("presets", output.schema()),
               member(&Settings::presets).convert_with(output));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << settings.outputs.size() << " outputs, "
                  << settings.presets.size() << " presets" << std::endl;
        tiny_schema::toml::write_file(settings, "effective.toml", binding);
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `2 outputs, 1 presets`. The second output gets its default
interval independently of the first. Each named preset receives the same checks.
Changing the preview interval to zero produces an error at `presets.preview.every`.

The saved `effective.toml` contains these values; formatting and table order may differ:

```toml
[[outputs]]
file = "trajectory.xyz"
every = 50

[[outputs]]
file = "restart.xyz"
every = 100

[presets.preview]
file = "preview.xyz"
every = 10
```

The same approach works with supported containers nested inside each other.
See [container mappings](../advanced/bindings.md#arrays-tensors-maps-and-tables)
for fixed arrays as well; the next example covers tensor fields.

[Previous: Check related settings](related-fields.md) ·
[Next: Load matrices with tensor fields](tensor-fields.md)
