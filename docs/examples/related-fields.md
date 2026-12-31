# 6. Check related settings

The output interval should not exceed the number of simulation steps. Add
that relationship check to the settings built in the previous example.

The new `.add_validator()` callback reads the two fields and throws an
`Error` if `output.every` exceeds `steps`. Its `Config` argument gives access to
the loaded values by name, including defaults. This check runs when loading
and when saving. The earlier checks on individual fields still apply.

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
        .field(Field::Int("sample_steps").min(1).array(), &Settings::sample_steps)
        .add_validator([](const Config& input) {
            const auto steps = input.get<std::int64_t>("steps");
            const auto output = input.get<Config>("output");
            if (output.get<std::int64_t>("every") > steps)
                throw Error("output.every must not exceed steps");
        });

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

The supplied file is accepted because `50 <= 1000`. Try changing
`every = 50` to `every = 2000` under `[output]`: loading fails with the message
`output.every must not exceed steps`.

This completes the basic settings example. The following chapters use these
pieces to handle collections of records, custom types, alternative input sources,
and more complex object construction.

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

[Previous: Add a list of sample steps](lists.md) ·
[Next: Reuse a record in lists and maps](record-collections.md)
