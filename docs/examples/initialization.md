# 13. Initialize before assigning members

A running simulation needs a seeded random engine, so its type has no default
constructor. It still has writable settings that should use ordinary field
assignment and custom member loading.

`.initialize()` creates the starting object from validated input. The binding
then assigns its members, including the `.load_from()` callback. This is the
hook to use when construction needs arguments but should not replace member loading.

The example also accepts an older `output_every` key, while saving the new
`[output]` form.

## input.toml

```toml
steps = 1000
output_every = 50
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <random>
#include <string>

struct Output
{
    std::string file;
    std::int64_t every;
};

struct Simulation
{
    explicit Simulation(std::int32_t initial_seed)
        : seed(initial_seed), engine(static_cast<std::mt19937::result_type>(initial_seed))
    {}

    std::int32_t seed;
    std::mt19937 engine;
    std::int64_t steps = 0;
    Output output{};
};

int main()
{
    using namespace tiny_schema;

    auto output = bind<Output>()
        .field(Field::String("file").default_value("trajectory.xyz"), &Output::file)
        .field(Field::Int("every").min(1).default_value(100), &Output::every);

    auto binding = bind<Simulation>()
        .field(Field::Int("seed").min(0).max(2147483647).default_value(17),
               &Simulation::seed)
        .field(Field::Int("steps").min(1), &Simulation::steps)
        .field(Field::Int("output_every").min(1).optional())
        .field(Field::Table("output", output.schema()).optional(),
               member(&Simulation::output)
                   .convert_with(output)
                   .load_from([output](TableView input) {
                       if (input.contains("output"))
                           return input["output"].as<Output>(output);
                       if (input.contains("output_every"))
                           return Output{"trajectory.xyz",
                                         input["output_every"].as<std::int64_t>()};
                       throw Error("Provide output or output_every");
                   }))
        .initialize([](const Config& input) {
            return Simulation{input.get<std::int32_t>("seed")};
        });

    try
    {
        auto simulation = tiny_schema::toml::load("input.toml", binding);
        std::cout << "Seed " << simulation.seed << ", output every "
                  << simulation.output.every << " steps" << std::endl;
        tiny_schema::toml::write_file(simulation, "effective.toml", binding);
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `Seed 17, output every 50 steps`:

1. Validation inserts the seed default and checks supplied fields.
2. The initializer constructs the engine with that seed.
3. Ordinary assignments load the seed and step count; the custom reader builds
   the output settings from `output_every`.

The saved `effective.toml` uses the resolved output table:

```toml
seed = 17
steps = 1000

[output]
file = "trajectory.xyz"
every = 50
```

Loading this saved form follows the reader's other branch. If both output forms
are present, this example uses the inline table. Missing both causes loading to
fail. Saving calls neither the initializer nor the custom reader.

The engine is runtime state and has no field mapping. Saving the seed records
how to start a new run; it does not checkpoint an engine that has already advanced.
An initializer can also capture application services or prepare storage for
indexed mappings. Captured dependencies must outlive their use.

`.construct()` would skip the custom reader and all automatic assignments.
The next example uses it deliberately for objects that cannot be assigned.
See [construction policies](../advanced/bindings.md#custom-construction) for the
complete rules.

[Previous: Accept inline settings or a file](file-sources.md) ·
[Next: Construct immutable objects](immutable-objects.md)
