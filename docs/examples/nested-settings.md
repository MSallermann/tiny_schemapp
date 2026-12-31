# 4. Group output settings

Add a filename and an interval for writing simulation output. Keep them
together in an `Output` struct and a matching `[output]` table in TOML.

First describe `Output` with its own binding. Then connect it to
`Settings::output` using the final `.field()` call: `Field::Table` describes
the `[output]` table, and `member(&Settings::output).convert_with(output)`
uses the child binding to load and save that member.

The outer load/save calls are unchanged. The `[output]` table is required here;
its missing filename gets the default `trajectory.xyz`.

## input.toml

```toml
steps = 1000
initial_state_file = "start.xyz"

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
               member(&Settings::output).convert_with(output));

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

The loaded object has `settings.output.every == 50` and
`settings.output.file == "trajectory.xyz"`. Saving writes both values inside
`[output]`, along with the settings from the previous examples.

The saved `effective.toml` contains these values; key order and formatting may differ:

```toml
steps = 1000
temperature = 300.0
initial_state_file = "start.xyz"

[output]
file = "trajectory.xyz"
every = 50
```

[Previous: An optional input file](optional-fields.md) ·
[Next: Add a list of sample steps](lists.md)
