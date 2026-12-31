# 5. Add a list of sample steps

Keep the nested output settings and add a list of steps at which the simulation
should take a sample.

`std::vector<std::int64_t>` stores the list. Adding `.array()` to the integer
field lets it read multiple values; `.min(1)` checks each value in the list.
The new field is required, and `sample_steps = []` is an accepted empty list.

Keep `sample_steps` before the `[output]` header in TOML so it belongs to the
main settings table.

## input.toml

```toml
steps = 1000
initial_state_file = "start.xyz"
sample_steps = [100, 500, 1000]

[output]
every = 50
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
#include <vector>

struct Output
{
    std::string file;
    std::int64_t every;
};

struct Settings
{
    std::int64_t steps;
    double temperature;
    std::optional<std::string> initial_state_file;
    Output output;
    std::vector<std::int64_t> sample_steps;
};

int main()
{
    using namespace tiny_schema;

    auto output = bind<Output>()
        .field(Field::String("file").default_value("trajectory.xyz"), &Output::file)
        .field(Field::Int("every").min(1).default_value(100), &Output::every);

    auto binding = bind<Settings>()
        .field(Field::Int("steps").min(1), &Settings::steps)
        .field(Field::Float("temperature").greater_than(0.0).default_value(300.0),
               &Settings::temperature)
        .field(Field::String("initial_state_file").optional(), &Settings::initial_state_file)
        .field(Field::Table("output", output.schema()),
               member(&Settings::output).convert_with(output))
        .field(Field::Int("sample_steps").min(1).array(), &Settings::sample_steps);

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << settings.steps << " steps at " << settings.temperature << " K\n";
        if (settings.initial_state_file)
            std::cout << "Initial state: " << *settings.initial_state_file << '\n';
        else
            std::cout << "Start from a new state\n";
        std::cout << settings.sample_steps.size() << " sample steps\n";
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

The program prints `3 sample steps`. The vector contains `100`, `500`, and
`1000` in that order, and saving preserves the list.

Try `sample_steps = [0, 100]`: loading rejects the zero entry. This check only
requires positive entries; it does not yet compare them with other fields.

The saved `effective.toml` contains these values; key order and formatting may differ:

```toml
steps = 1000
temperature = 300.0
initial_state_file = "start.xyz"
sample_steps = [100, 500, 1000]

[output]
file = "trajectory.xyz"
every = 50
```

[Previous: Group output settings](nested-settings.md) ·
[Next: Check related settings](related-fields.md)
