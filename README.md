# tiny_schema++

A small C++20 header-only library for loading TOML into ordinary C++ settings
objects. Check input, supply defaults, and save the settings used by your program.

[Setup](https://msallermann.github.io/tiny_schemapp/getting-started.html) ·
[Worked examples](https://msallermann.github.io/tiny_schemapp/index.html#worked-examples) ·
[Advanced guide](https://msallermann.github.io/tiny_schemapp/advanced/index.html) ·
[API reference](https://msallermann.github.io/tiny_schemapp/api/index.html)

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
[setup](https://msallermann.github.io/tiny_schemapp/getting-started.html)
for build and run commands and other layouts.

## Build on the example

Start by extending the same settings object a step at a time:

1. [Load and save settings](https://msallermann.github.io/tiny_schemapp/examples/load-and-save.html).
2. [Add defaults and input checks](https://msallermann.github.io/tiny_schemapp/examples/defaults-and-checks.html).
3. [Make an input file optional](https://msallermann.github.io/tiny_schemapp/examples/optional-fields.html).
4. [Group output settings in a nested table](https://msallermann.github.io/tiny_schemapp/examples/nested-settings.html).
5. [Add a list of sample steps](https://msallermann.github.io/tiny_schemapp/examples/lists.html).
6. [Check a relationship between fields](https://msallermann.github.io/tiny_schemapp/examples/related-fields.html).

Then [go further](https://msallermann.github.io/tiny_schemapp/index.html#go-further)
with records in lists and maps,
[tensor fields](https://msallermann.github.io/tiny_schemapp/examples/tensor-fields.html),
custom types and containers,
`converter<T>`, reusable file sources, construction hooks,
tagged configurations with custom wrappers, `std::any`, `std::variant`, or
base-class pointers, recursive trees, and
[named schemas for a file inventory](https://msallermann.github.io/tiny_schemapp/examples/named-definitions.html).
You can also generate a configuration reference by
[exporting and rendering a schema](https://msallermann.github.io/tiny_schemapp/examples/schema-export.html) as an HTML
page.

Every example includes complete C++ and matching TOML. The
[Advanced guide](https://msallermann.github.io/tiny_schemapp/advanced/index.html)
explains the detailed contracts behind them.
