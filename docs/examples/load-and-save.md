# 1. Load and save settings

Start with a simulation that needs a step count and a temperature. Load both
from a TOML file, use them as ordinary C++ members, and save them again.

`bind<Settings>()` connects the file to the struct. Each `.field()` pairs a
TOML key with a C++ member. `Field::Int` expects an integer; `Field::Float` expects
a floating-point value, so write `300.0` in the input.

`toml::load()` returns a `Settings`. `toml::write_file()` saves it using the same
binding. The `catch` block prints a readable message if the file cannot be loaded
or saved.

## input.toml

```toml
steps = 1000
temperature = 300.0
```

## main.cpp

This is the complete program. Use the [same build commands](../getting-started.md)
for every example.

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

## Result

The program prints `1000 steps at 300 K` and writes the same settings to
`effective.toml`. Both fields are required in this first example.

The saved `effective.toml` contains these values; key order and formatting may differ:

```toml
steps = 1000
temperature = 300.0
```

[Previous: Setup](../getting-started.md) ·
[Next: Defaults and input checks](defaults-and-checks.md)
