# 2. Defaults and input checks

Keep the same two fields, but require a positive step count and temperature.
Also let the user omit the temperature and use `300.0` as its default.

Two additions do the work: `.min(1)` rejects a step count below one, and
`.greater_than(0.0).default_value(300.0)` checks the temperature and supplies it
when missing. The struct and the load/save calls stay the same.

## input.toml

```toml
steps = 1000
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
        .field(Field::Int("steps").min(1), &Settings::steps)
        .field(Field::Float("temperature").greater_than(0.0).default_value(300.0),
               &Settings::temperature);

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

The missing temperature becomes `300.0`, so the program prints
`1000 steps at 300 K`. Saving writes that default explicitly.

Try changing the input to `steps = 0`: loading fails and the error identifies
`steps`. A supplied `temperature = -1.0` also fails; a default only fills in a
missing value.

The saved `effective.toml` contains these values; key order and formatting may differ:

```toml
steps = 1000
temperature = 300.0
```

[Previous: Load and save settings](load-and-save.md) ·
[Next: An optional input file](optional-fields.md)
