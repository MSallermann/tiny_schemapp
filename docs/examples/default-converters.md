# 11. Make a binding the default converter

The `Output` record now appears throughout the application. Instead of passing
its binding to each member mapping, make that binding the default conversion
for `Output`.

A specialization of `tiny_schema::converter<Output>` supplies this behavior at
compile time. Since a record binding already has `read()` and `write()`, the
specialization can inherit those operations. No conversion logic needs duplicating.

## input.toml

```toml
[[outputs]]
file = "trajectory.xyz"
every = 50

[[outputs]]
file = "restart.xyz"

[presets.preview]
file = "preview.xyz"
every = 10
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>
#include <vector>

struct Output
{
    std::string file;
    std::int64_t every;
};

tiny_schema::RecordBinding<Output> make_output_binding()
{
    using namespace tiny_schema;
    return bind<Output>()
        .field(Field::String("file"), &Output::file)
        .field(Field::Int("every").min(1).default_value(100), &Output::every);
}

template <>
struct tiny_schema::converter<Output> : tiny_schema::RecordBinding<Output>
{
    converter() : RecordBinding<Output>(make_output_binding()) {}
};



struct Settings
{
    std::vector<Output> outputs;
    std::map<std::string, Output> presets;
};

int main()
{
    using namespace tiny_schema;

    auto output = make_output_binding();
    auto binding = bind<Settings>()
        .field(Field::Table("outputs", output.schema()).array(), &Settings::outputs)
        .field(Field::Map("presets", output.schema()), &Settings::presets);

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        auto saved = binding.to_config(settings);

        // These calls also find converter<Output>, including inside the vector.
        auto outputs = saved.get<std::vector<Output>>("outputs");
        auto encoded = to_value(outputs);
        auto restored = ValueView(encoded).as<std::vector<Output>>();
        std::cout << restored.size() << " outputs" << std::endl;

        tiny_schema::toml::write_file(saved, "effective.toml");
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The program prints `2 outputs`. The member mappings, `get()`, `as()`, and
`to_value()` all use the same record conversion without an explicit converter.
The saved `effective.toml` contains:

```toml
[[outputs]]
file = "trajectory.xyz"
every = 50

[[outputs]]
file = "restart.xyz"
every = 100

[presets.preview]
file = "preview.xyz"
every = 10
```

In a real application, put the factory and specialization in a shared header and
mark the factory `inline`. Include it before the first use that would instantiate
`converter<Output>` in every translation unit.

The factory is defined first, so the specialization's constructor can call it.
No forward declaration is needed here: the factory binds the string and integer
members and does not use default conversion of `Output` itself.

A forward declaration is another way to order the code: declare the factory,
define the specialization, then define the factory. The declaration makes the
function callable before its body appears. That arrangement is useful when the
factory itself needs the specialization to be visible. It is not a requirement
of inheriting from `RecordBinding`, and a declaration with only an undeduced
`auto` return type would not suffice.

This is different from `make_converter()`, which only creates a local object.
You can also write `read(ValueView) -> T` and `write(const T&) -> Value` directly
in a specialization, for example to make the earlier scalar temperature conversion
the default.

The parent still needs explicit field schemas. This specialization does not add
`Output::schema()`, so continue using `toml::load(filename, binding)` rather
than the one-argument `toml::load<Output>(filename)`.

The [advanced converter guide](../advanced/converters.md#making-a-binding-the-default-converter)
also shows how to share one binding instance instead of rebuilding it for each
default converter.

[Previous: Adapt an application container](custom-containers.md) ·
[Next: Accept inline settings or a file](file-sources.md)
