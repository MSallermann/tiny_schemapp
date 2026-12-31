# 14. Construct immutable objects

Some applications freeze a run plan after validation. Its members have no setters,
and even its nested output policy must be built through a constructor.

Use getter-only `property()` mappings to describe saving, and `.construct()`
to build each complete object. The parent constructor explicitly reads the child
through its binding, which invokes the child's constructor in turn.

## input.toml

```toml
steps = 1000

[output]
every = 50
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>

class Output
{
  public:
    Output(std::string file, std::int64_t every)
        : file_(std::move(file)), every_(every)
    {}

    const std::string& file() const { return file_; }
    std::int64_t every() const { return every_; }

  private:
    const std::string file_;
    const std::int64_t every_;
};

class RunPlan
{
  public:
    RunPlan(std::int64_t steps, Output output)
        : steps_(steps), output_(std::move(output))
    {}

    std::int64_t steps() const { return steps_; }
    const Output& output() const { return output_; }

  private:
    const std::int64_t steps_;
    const Output output_;
};

int main()
{
    using namespace tiny_schema;

    auto output = bind<Output>()
        .field(Field::String("file").default_value("trajectory.xyz"),
               property(&Output::file))
        .field(Field::Int("every").min(1).default_value(100),
               property(&Output::every))
        .construct([](const Config& input) {
            return Output{input.get<std::string>("file"),
                          input.get<std::int64_t>("every")};
        });

    auto binding = bind<RunPlan>()
        .field(Field::Int("steps").min(1), property(&RunPlan::steps))
        .field(Field::Table("output", output.schema()),
               property(&RunPlan::output).convert_with(output))
        .construct([output](const Config& input) {
            return RunPlan{input.get<std::int64_t>("steps"),
                           input.get<Output>("output", output)};
        });

    try
    {
        const auto plan = tiny_schema::toml::load("input.toml", binding);
        std::cout << plan.steps() << " steps, output every "
                  << plan.output().every() << " steps" << std::endl;
        tiny_schema::toml::write_file(plan, "effective.toml", binding);
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `1000 steps, output every 50 steps`. Neither type is default
constructible or assignable. Both can still be loaded, used, and saved.
The saved `effective.toml` contains:

```toml
steps = 1000

[output]
file = "trajectory.xyz"
every = 50
```

Defaults and validation run before either construction callback. Saving uses
the getters and the child converter, without invoking the constructors through
these callbacks.

Each `.construct()` callback is responsible for all values in its own object.
It bypasses that binding's setters and `.load_from()` callbacks; registration
order does not change this. Reading the child explicitly still uses the child's
own conversion policy.

Keep `.initialize()` for writable objects that need a starting constructor.
Use `.construct()` for a factory that assembles the final object, as here.
They cannot be combined on the same binding.

[Previous: Initialize before assigning members](initialization.md) ·
[Next: Choose different configuration types with a tag](tagged-configurations.md)
