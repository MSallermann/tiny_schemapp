# 12. Accept inline settings or a file

Users want to reuse an output configuration across runs. Allow either an
`[output]` table in the main file or `output_file = "output.toml"`.
After loading, application code always sees an ordinary `Output`.

Write an application helper that adds the two input fields and customizes how the
member is loaded. It returns a regular `RecordBinding`, so normal loading,
validation, nesting, and saving still work.

This helper belongs in application code; it is not a tiny_schema library function.

## input.toml

```toml
steps = 1000
output_file = "output.toml"
```

## output.toml

Save this second file in the same working directory. Its fields are at the root,
without an `[output]` header:

```toml
file = "trajectory.xyz"
every = 50
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>

struct Output
{
    std::string file;
    std::int64_t every;
};

struct Settings
{
    std::int64_t steps;
    Output output;
};

template <class Parent, class Child, class Owner>
tiny_schema::RecordBinding<Parent> with_file_source(
    tiny_schema::RecordBinding<Parent> binding,
    std::string key, Child Owner::* pointer,
    tiny_schema::RecordBinding<Child> child, std::string path_key)
{
    using namespace tiny_schema;

    binding
        .field(Field::String(path_key).optional())
        .field(Field::Table(key, child.schema()).optional(),
               member(pointer)
                   .convert_with(child)
                   .load_from([child, key, path_key](TableView input) -> Child {
                       if (input.contains(path_key))
                           return tiny_schema::toml::load(
                               input[path_key].template as<std::string>(), child);
                       return input[key].template as<Child>(child);
                   }))
        .add_validator([key, path_key](const Config& input) {
            if (!input.contains(key) && !input.contains(path_key))
                throw Error("Provide either " + key + " or " + path_key);
        });
    return binding;
}

int main()
{
    using namespace tiny_schema;

    auto output = bind<Output>()
        .field(Field::String("file").default_value("trajectory.xyz"), &Output::file)
        .field(Field::Int("every").min(1).default_value(100), &Output::every);

    auto binding = with_file_source(
        bind<Settings>().field(Field::Int("steps").min(1), &Settings::steps),
        "output", &Settings::output, output, "output_file");

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << settings.output.file << " every "
                  << settings.output.every << " steps" << std::endl;
        tiny_schema::toml::write_file(settings, "effective.toml", binding);

        // The saved form can be loaded by exactly the same binding.
        auto restored = tiny_schema::toml::load("effective.toml", binding);
        std::cout << "Reloaded " << restored.output.file << std::endl;
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << std::endl;
        return 1;
    }
}
```

## Result

The member's `.load_from()` callback receives the surrounding table and resolves
the file. The child binding validates either source. The program prints
`trajectory.xyz every 50 steps` and then confirms that it reloaded the saved form.

Saving uses `.convert_with(child)` and writes the resolved values inline.
The path field has no member mapping, so it is absent from `effective.toml`:

```toml
steps = 1000

[output]
file = "trajectory.xyz"
every = 50
```

You can use that saved form as the main input too, with no second file. If both
forms are supplied, the path wins. Any supplied inline table must still pass
schema validation before member loading begins. Omitting both forms reports
`Provide either output or output_file`.

Relative paths are resolved from the process's working directory, including
paths inside the main file. This helper does not resolve them relative to that
file's directory. It performs file I/O only during loading, and it captures its
keys and child binding by value.

For retaining the source path and the exact callback rules, see
[member loading](../advanced/member-loading.md).

The [configuration wrapper example](configuration-wrappers.md) puts inline/file
selection in a reusable settings type. It keeps the tag beside the payload
fields, resolves paths relative to the main file, and composes through a vector.

[Previous: Make a binding the default converter](default-converters.md) ·
[Next: Initialize before assigning members](initialization.md)
