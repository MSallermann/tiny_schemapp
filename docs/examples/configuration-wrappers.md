# 21. Give an application type a configuration wrapper

An application already has a `MoleculeType` and a binding for its name and mass.
Its potential configuration should accept a molecule type inline or refer to a
standalone file. Both forms must produce the same application object.

A small `MoleculeTypeSettings` wrapper owns that configuration interface. It
contains the resolved `MoleculeType`, declares the two input forms, loads either
source, and chooses how to save the result. The application type and its existing
binding remain usable on their own.

This example loads two molecule types. Type `A` is inline; type `B` comes from a
file whose path is relative to the main configuration file. The same binding can
then save everything inline or retain file references, selected per call.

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
#include <optional>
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

struct LoadOptions
{
    std::filesystem::path base_directory;
};

struct SaveOptions
{
    bool preserve_file_sources = false;
};

struct MoleculeTypeSettings
{
    MoleculeType value;
    std::optional<std::filesystem::path> source_path;

    static tiny_schema::Schema schema()
    {
        using namespace tiny_schema;
        return Schema::Tagged("source", {
            {"inline", make_molecule_type_binding().schema()},
            {"file", Schema{Field::String("path")}}});
    }

    static MoleculeTypeSettings from_config(
        const tiny_schema::Config& config,
        const tiny_schema::ReadContext& context = {})
    {
        using namespace tiny_schema;
        const Config validated(config.values(), schema());
        const auto binding = make_molecule_type_binding();
        if (validated.get<std::string>("source") == "file")
        {
            const auto* options = context.get_if<LoadOptions>();
            const auto base = options ? options->base_directory : std::filesystem::path{};
            const auto path = std::filesystem::absolute(
                base / validated.get<std::string>("path")).lexically_normal();
            // A nested file gets its own base directory; other options stay available.
            const LoadOptions child_options{path.parent_path()};
            const auto child_context = context.with(child_options);
            return {tiny_schema::toml::load(path.string(), binding, child_context), path};
        }

        // The wrapper owns the tag; the molecule binding accepts only its payload.
        auto payload = validated.values();
        payload.erase("source");
        return {binding.from_config(Config(payload, binding.schema()), context), std::nullopt};
    }

    tiny_schema::Config to_config(const tiny_schema::WriteContext& context = {}) const
    {
        using namespace tiny_schema;
        const auto* options = context.get_if<SaveOptions>();
        if (options && options->preserve_file_sources && source_path)
        {
            return Config(make_table({{"source", "file"}, {"path", source_path->string()}}),
                          schema());
        }
        // The default saves resolved values in a self-contained file.
        return make_molecule_type_binding().to_config(value, context)
            .with_values({{"source", "inline"}}, schema());
    }
};

struct PotentialSettings
{
    std::vector<MoleculeTypeSettings> molecule_types;
};

tiny_schema::RecordBinding<PotentialSettings> make_potential_binding()
{
    using namespace tiny_schema;
    return bind<PotentialSettings>()
        .field(Field::Table("molecule_types", MoleculeTypeSettings::schema()).array(),
               &PotentialSettings::molecule_types);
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
        const auto binding = make_potential_binding();
        const LoadOptions load_options{input.parent_path()};
        const auto settings = tiny_schema::toml::load(
            input.string(), binding, tiny_schema::ReadContext{load_options});
        for (const auto& entry : settings.molecule_types)
        {
            const MoleculeType& molecule = entry.value;
            std::cout << molecule.name << ": mass = " << molecule.mass << '\n';
        }

        tiny_schema::toml::write_file(settings, "effective.toml", binding);
        const SaveOptions save_options{true};
        tiny_schema::toml::write_file(settings, "references.toml", binding,
                                      tiny_schema::WriteContext{save_options});
        const auto restored = tiny_schema::toml::load("effective.toml", binding);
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
The supplied `LoadOptions` makes `types/B.toml` resolve to
`configs/types/B.toml`. tiny_schema forwards the supplied options through child
conversions; the application supplies the directory explicitly.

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
saves resolved values inline by default. This is the portable snapshot of the data.

The second export, `references.toml`, uses the same binding with
`SaveOptions{true}`. Entry `A` remains inline, and entry `B` uses `source = "file"`
and its absolute source path. The path is retained explicitly in the wrapper;
conversion cannot recover it from `MoleculeType` alone. This output depends on
the external file and is not a snapshot. It does not update that file: if you
modify the resolved molecule, choose inline output or implement an application
policy that also updates the referenced resource.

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

`ReadContext` and `WriteContext` carry the options through the record and vector.
The default domain converter prefers `from_config(config, context)` and
`to_config(context)` when those methods exist; ordinary methods still work.
No binding is rebuilt when options change between calls.

These contexts borrow the option objects. Keep the options alive until conversion
finishes. `get_if<T>()` looks up the exact option type and returns `nullptr` when
it is absent. Omitting context supplies an empty context: this wrapper then
resolves relative input paths from the working directory and saves inline.
The library does not infer a directory or choose a source policy.

When loading an external file, `context.with(child_options)` replaces just the
base-directory option for that nested conversion, retaining any other application
options. Its local `child_options` remains alive until the nested load returns.

You can also load a wrapper directly with
`tiny_schema::toml::load<MoleculeTypeSettings>(filename, context)`. That file must
contain one tagged entry at its root. Or call
`MoleculeTypeSettings::from_config(config, context)` directly. Custom converters
can accept context too; see [conversion context](../advanced/conversion-context.md).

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
that binding reject an extra key. For inline output, `with_values()` adds the tag and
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
[conversion context](../advanced/conversion-context.md) for passing other
application options through readers and writers.

[Previous: Build values from application objects](value-builders.md) ·
[Next: Share context across independent components](shared-context.md)
