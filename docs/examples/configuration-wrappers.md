# 21. Give an application type a configuration wrapper

An application already has a `MoleculeType` and a binding for its name and mass.
Its potential configuration should accept a molecule type inline or refer to a
standalone file. Both forms must produce the same application object.

A small `MoleculeTypeSettings` wrapper owns that configuration interface. It
contains the resolved `MoleculeType`, declares the two input forms, loads either
source, and chooses how to save the result. The application type and its existing
binding remain usable on their own.

This example loads two molecule types. Type `A` is inline; type `B` comes from a
file whose path is relative to the main configuration file.

## configs/input.toml

```toml
[[molecule_types]]
source = "inline"
name = "A"
mass = 1.0

[[molecule_types]]
source = "file"
path = "types/B.toml"
```

## configs/types/B.toml

The standalone file contains only the molecule type's own fields:

```toml
name = "B"
mass = 2.0
```

The `source` tag and inline fields sit together in each entry. There is no
additional payload table. The two sources describe ways to obtain a
`MoleculeType`; they do not represent different C++ subclasses.

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <filesystem>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

struct MoleculeType
{
    std::string name;
    double mass;
};

tiny_schema::RecordBinding<MoleculeType> make_molecule_type_binding()
{
    using namespace tiny_schema;
    return bind<MoleculeType>()
        .field(Field::String("name"), &MoleculeType::name)
        .field(Field::Float("mass").greater_than(0.0), &MoleculeType::mass);
}

struct MoleculeTypeSettings
{
    MoleculeType value;

    static tiny_schema::Schema schema()
    {
        using namespace tiny_schema;
        return Schema::Tagged("source", {
            {"inline", make_molecule_type_binding().schema()},
            {"file", Schema{Field::String("path")}}});
    }

    static MoleculeTypeSettings from_config(
        const tiny_schema::Config& config,
        const std::filesystem::path& base_directory = {})
    {
        using namespace tiny_schema;
        const Config validated(config.values(), schema());
        const auto binding = make_molecule_type_binding();
        if (validated.get<std::string>("source") == "file")
        {
            const auto path = base_directory / validated.get<std::string>("path");
            return {tiny_schema::toml::load(path.string(), binding)};
        }

        // The wrapper owns the tag; the molecule binding accepts only its payload.
        auto payload = validated.values();
        payload.erase("source");
        return {binding.from_config(Config(payload, binding.schema()))};
    }

    tiny_schema::Config to_config() const
    {
        // Save the resolved value, including the wrapper's inline tag.
        return make_molecule_type_binding().to_config(value)
            .with_values({{"source", "inline"}}, schema());
    }
};

struct PotentialSettings
{
    std::vector<MoleculeTypeSettings> molecule_types;
};

tiny_schema::RecordBinding<PotentialSettings> make_potential_binding(
    std::filesystem::path base_directory)
{
    using namespace tiny_schema;

    // Capture the directory once; container conversion passes this reader
    // to each molecule-type entry.
    auto molecule_type = make_converter<MoleculeTypeSettings>(
        [base_directory = std::move(base_directory)](ValueView input) {
            return MoleculeTypeSettings::from_config(input.as<Config>(), base_directory);
        },
        [](const MoleculeTypeSettings& settings) {
            return to_value(settings); // The default converter calls to_config().
        });

    return bind<PotentialSettings>()
        .field(Field::Table("molecule_types", MoleculeTypeSettings::schema()).array(),
               member(&PotentialSettings::molecule_types).convert_with(molecule_type));
}

int main(int argc, char** argv)
{
    if (argc > 2)
    {
        std::cerr << "Usage: " << argv[0] << " [input.toml]\n";
        return 1;
    }

    try
    {
        const std::filesystem::path input = argc == 2 ? argv[1] : "configs/input.toml";
        const auto binding = make_potential_binding(input.parent_path());
        const auto settings = tiny_schema::toml::load(input.string(), binding);
        for (const auto& entry : settings.molecule_types)
        {
            const MoleculeType& molecule = entry.value;
            std::cout << molecule.name << ": mass = " << molecule.mass << '\n';
        }

        tiny_schema::toml::write_file(settings, "effective.toml", binding);
        const auto restored = tiny_schema::toml::load(
            "effective.toml", make_potential_binding({}));
        std::cout << "Reloaded " << restored.molecule_types.size() << " molecule types\n";
    }
    catch (const tiny_schema::Error& error)
    {
        std::cerr << tiny_schema::format_error(error) << '\n';
        return 1;
    }
}
```

## Run and inspect the saved form

Create the `configs/` and `configs/types/` directories and save the TOML files
above. Build with the [usual setup](../getting-started.md), then run from the
application directory:

```sh
./build/simulation configs/input.toml
```

The program prints:

```text
A: mass = 1
B: mass = 2
Reloaded 2 molecule types
```

The main file lives under `configs/`, while the process runs from its parent.
The captured base directory makes `types/B.toml` resolve to
`configs/types/B.toml`. tiny_schema does not infer that directory from the
loader's filename or pass it automatically to child conversions.

`effective.toml` is written in the current working directory. Both entries use
the inline representation; key order and formatting may differ:

```toml
[[molecule_types]]
source = "inline"
name = "A"
mass = 1.0

[[molecule_types]]
source = "inline"
name = "B"
mass = 2.0
```

You can move this saved file elsewhere and load it without `B.toml`. The wrapper
stores the resolved value, so saving neither remembers the original path nor
writes back to the referenced file. To preserve the source choice, store that
information in the wrapper and use it in `to_config()`.

## Why the wrapper composes

The wrapper provides the library's existing domain conversion methods:

| Method | Responsibility |
| --- | --- |
| `schema()` | Describe the accepted configuration, including the source tag. |
| `from_config()` | Validate that interface and construct the resolved value. |
| `to_config() const` | Return the chosen saved representation as a validated `Config`. |

The default `converter<MoleculeTypeSettings>` recognizes `from_config()` and
`to_config()`; no specialization or registration is needed. The wrapper can
therefore appear in a member, vector, or string-keyed map. `get<T>()`, `as<T>()`,
and `to_value()` use those methods through ordinary container conversion.
The wrapper itself does not need to be a `RecordBinding`.

The local converter in the complete program supplies one extra piece of context:
the base directory. Its reader is used for every vector element, and its writer
delegates to the wrapper's default conversion. Omitting that local converter is
also valid:

```cpp
auto binding = tiny_schema::bind<PotentialSettings>()
    .field(tiny_schema::Field::Table("molecule_types", MoleculeTypeSettings::schema()).array(),
           &PotentialSettings::molecule_types);
```

This version calls `from_config(config)` with its default empty directory, so
relative file references resolve from the process's working directory. A
default argument makes the one-argument call available; it does not provide
per-file context. Choose the explicit converter when that context matters.

You can also load a wrapper directly with
`tiny_schema::toml::load<MoleculeTypeSettings>(filename)`. That file must contain
one tagged entry at its root, and the same default-directory rule applies. A
caller with context can instead call `MoleculeTypeSettings::from_config(config,
base_directory)` directly.

## Validation and the source tag

The parent declares `MoleculeTypeSettings::schema()` explicitly. Schema
validation rejects an unknown or missing `source`, a missing file `path`, and
invalid inline molecule fields before member loading begins. Mixing the file
branch with inline fields is rejected too: each branch accepts its own fields.

The wrapper also validates inside `from_config()` so direct callers get the
same checks. The default domain converter does not automatically call
`T::schema()` when extracting a member. File contents are checked by the
molecule binding when the wrapper loads them; file I/O happens during conversion,
not while declaring or exporting the wrapper's schema.

For inline input, `source` is removed before invoking the molecule binding,
because it is part of the wrapper's interface. Passing it through would make
that binding reject an extra key. On output, `with_values()` adds the tag and
validates the combined table against the wrapper schema. The same binding
still reads and writes standalone molecule files containing only `name` and
`mass`.

Try `source = "other"`, remove `path`, or set either mass to `0.0`: loading
fails. Change the file contents and load the original input again: the resolved
value changes. Reloading an earlier `effective.toml` continues to use its saved
inline values.

## Other uses for the same pattern

A wrapper gives an application type a particular configuration interface. Its
methods can delegate most of the work to existing bindings while adding input
forms, validation, construction context, or a chosen output representation.
For example, another wrapper could accept a preset name, turn user-facing units
into the application's units, or combine a value with provenance metadata.
Different wrappers can give the same underlying type different interfaces.

Keep these wrappers in application code. See [domain conversion
methods](../advanced/domain-types.md) for the full contracts and
[local converters](../advanced/converters.md#external-and-local-converters) for
passing other construction context.

[Previous: Build values from application objects](value-builders.md) ·
[Next: Advanced guide](../advanced/index.md)
