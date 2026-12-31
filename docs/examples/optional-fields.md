# 3. An optional input file

Some runs start from a saved state; others start fresh. Add an optional filename
to the same settings object so both inputs are accepted.

Store the filename in `std::optional<std::string>` and mark its field
`.optional()`. When the key is present, the member contains that string. When
the key is absent, it stays `std::nullopt`. The program checks this before using
the filename. Reading the state file itself is application code.

## input.toml

```toml
steps = 1000
initial_state_file = "start.xyz"
```

## main.cpp

This is the complete program. Use the [same build commands](../getting-started.md)
for every example.

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>

struct Settings
{
    std::int64_t steps;
    double temperature;
    std::optional<std::string> initial_state_file;
};

int main()
{
    using namespace tiny_schema;

    auto binding = bind<Settings>()
        .field(Field::Int("steps").min(1), &Settings::steps)
        .field(Field::Float("temperature").greater_than(0.0).default_value(300.0),
               &Settings::temperature)
        .field(Field::String("initial_state_file").optional(), &Settings::initial_state_file);

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << settings.steps << " steps at " << settings.temperature << " K\n";
        if (settings.initial_state_file)
            std::cout << "Initial state: " << *settings.initial_state_file << '\n';
        else
            std::cout << "Start from a new state\n";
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

The program prints `Initial state: start.xyz` after the step count and
temperature. It also writes the filename to `effective.toml`.

Remove `initial_state_file` from the input to start fresh. The program then
prints `Start from a new state`, and the saved TOML omits the filename too.
Unlike the temperature default, this field has no replacement value.

The saved `effective.toml` contains these values; key order and formatting may differ:

```toml
steps = 1000
temperature = 300.0
initial_state_file = "start.xyz"
```

[Previous: Defaults and input checks](defaults-and-checks.md) ·
[Next: Group output settings](nested-settings.md)
