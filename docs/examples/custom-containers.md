# 10. Adapt an application container

Suppose the application stores pending outputs in an `OutputQueue` with
`append()` and `at()`, rather than a standard vector. Give the whole queue an
array representation and delegate each entry to the existing `Output` binding.

This separates two jobs: the queue converter traverses the container, while the
record binding converts one output. Neither the queue nor `Output` needs
library-specific methods.

## input.toml

```toml
[[outputs]]
file = "trajectory.xyz"
every = 50

[[outputs]]
file = "restart.xyz"
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

struct Output
{
    std::string file;
    std::int64_t every;
};

class OutputQueue
{
  public:
    void append(Output output) { entries_.push_back(std::move(output)); }
    std::size_t size() const { return entries_.size(); }
    const Output& at(std::size_t index) const { return entries_.at(index); }

  private:
    std::vector<Output> entries_;
};

struct Settings
{
    OutputQueue outputs;
};

int main()
{
    using namespace tiny_schema;

    auto output = bind<Output>()
        .field(Field::String("file"), &Output::file)
        .field(Field::Int("every").min(1).default_value(100), &Output::every);

    auto queue = make_converter<OutputQueue>(
        [output](ValueView input) {
            OutputQueue result;
            for (auto item : input.as_array())
                result.append(item.as<Output>(output));
            return result;
        },
        [output](const OutputQueue& values) {
            return make_array(values.size(), [&](std::size_t index) {
                return to_value(values.at(index), output);
            });
        });

    auto binding = bind<Settings>()
        .field(Field::Table("outputs", output.schema()).array().default_empty(),
               member(&Settings::outputs).convert_with(queue));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << settings.outputs.size() << " queued outputs" << std::endl;
        tiny_schema::toml::write_file(settings, "effective.toml", binding);
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `2 queued outputs`. The second entry receives the record
binding's default interval. The saved `effective.toml` is:

```toml
[[outputs]]
file = "trajectory.xyz"
every = 50

[[outputs]]
file = "restart.xyz"
every = 100
```

An empty input file is accepted too: the default creates an empty queue, and
saving writes `outputs = []`. An invalid interval is reported with its array
index before the queue is populated.

`queue` converts the complete container; `output` converts its elements.
The same pattern can adapt third-party containers, matrices, or storage with
insertion methods of its own. The converter owns a copy of the element binding.
It returns owning C++ objects and keeps no borrowed input views.

See [composing custom containers](../advanced/converters.md#composing-custom-containers-with-element-converters)
for a reusable adapter accepting different container and element types.
The [value builder example](value-builders.md) explains when to use `make_array`
and how it composes with `make_table`, `make_tensor`, and domain converters.

[Previous: Give a scalar an application type](custom-types.md) ·
[Next: Make a binding the default converter](default-converters.md)
