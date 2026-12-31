# tiny_schema++

A small C++20 header-only library for loading TOML into ordinary C++ settings
objects. Check input, supply defaults, and save the settings used by your program.

[Setup](docs/getting-started.md) · [Worked examples](docs/index.md#worked-examples) ·
[Advanced guide](docs/advanced/index.md) · [API reference](docs/api/index.md)

## Load and save settings

Start with this `input.toml`:

```toml
steps = 1000
temperature = 300.0
```

This complete `main.cpp` reads it into a struct and saves the values to `effective.toml`:

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>

struct Settings
{
    std::int64_t steps;
    double temperature;
};

int main()
{
    using namespace tiny_schema;

    auto binding = bind<Settings>()
        .field(Field::Int("steps"), &Settings::steps)
        .field(Field::Float("temperature"), &Settings::temperature);

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << settings.steps << " steps at " << settings.temperature << " K\n";
        tiny_schema::toml::write_file(settings, "effective.toml", binding);
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

Each `.field()` pairs a TOML key with a C++ member. After loading, use the
settings like any other C++ object. Saving uses the same binding.

## Add the library

Place this repository at `external/tiny_schema++` in your application and use:

```cmake
cmake_minimum_required(VERSION 3.24)
project(simulation LANGUAGES CXX)

add_subdirectory(external/tiny_schema++)
add_executable(simulation main.cpp)
target_link_libraries(simulation PRIVATE tiny_schema::tiny_schema)
```

The target supplies C++20, the headers, and toml++. See
[setup](docs/getting-started.md) for build and run commands and other layouts.

## Build on the example

Start by extending the same settings object a step at a time:

1. [Load and save settings](docs/examples/load-and-save.md).
2. [Add defaults and input checks](docs/examples/defaults-and-checks.md).
3. [Make an input file optional](docs/examples/optional-fields.md).
4. [Group output settings in a nested table](docs/examples/nested-settings.md).
5. [Add a list of sample steps](docs/examples/lists.md).
6. [Check a relationship between fields](docs/examples/related-fields.md).

Then [go further](docs/index.md#go-further) with records in lists and maps,
[tensor fields](docs/examples/tensor-fields.md), custom types and containers,
`converter<T>`, reusable file sources, construction hooks,
tagged configurations with custom wrappers, `std::any`, `std::variant`, or
base-class pointers, recursive trees, and
[named schemas for a file inventory](docs/examples/named-definitions.md).
You can also generate a configuration reference by
[exporting and rendering a schema](docs/examples/schema-export.md) as an HTML
page.

Every example includes complete C++ and matching TOML. The
[Advanced guide](docs/advanced/index.md) explains the detailed contracts behind them.
