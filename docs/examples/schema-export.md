# 18. Export and render a schema

Generate a configuration reference from the same binding that loads your
application's settings. Add labels and descriptions to the declarations, export
them as TOML, then render the export as a standalone HTML page.

This program has two modes: its normal run loads `input.toml` and saves
`effective.toml`; `--export-schema` writes `schema.toml` without reading an input
file or constructing a settings object.

## input.toml

```toml
steps = 5000

[output]
every = 50
```

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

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

int main(int argc, char** argv)
{
    using namespace tiny_schema;

    auto output = bind<Output>()
        .field(Field::String("file").default_value("trajectory.xyz")
                   .label("Output file")
                   .description("Destination for the saved trajectory."),
               &Output::file)
        .field(Field::Int("every").min(1).default_value(100)
                   .label("Output interval")
                   .description("Write one frame every this many steps."),
               &Output::every);

    auto binding = bind<Settings>()
        .field(Field::Int("steps").min(1).default_value(1000)
                   .label("Simulation steps")
                   .description("Number of integration steps to run."),
               &Settings::steps)
        .field(Field::Float("temperature").greater_than(0.0).default_value(300.0)
                   .label("Temperature")
                   .description("Target temperature in kelvin."),
               &Settings::temperature)
        .field(Field::String("initial_state_file").optional()
                   .label("Initial state")
                   .description("Optional restart file; omit to start from a new state."),
               &Settings::initial_state_file)
        .field(Field::Table("output", output.schema())
                   .label("Trajectory output")
                   .description("Where and how often to save frames."),
               member(&Settings::output).convert_with(output));

    try
    {
        if (argc == 2 && std::string_view{argv[1]} == "--export-schema")
        {
            const auto schema = binding.schema();
            schema.validate();
            const Config exported(export_schema(schema), exported_schema_schema());
            tiny_schema::toml::write_file(exported, "schema.toml");
            std::cout << "Wrote schema.toml\n";
            return 0;
        }

        if (argc != 1)
        {
            std::cerr << "Usage: " << argv[0] << " [--export-schema]\n";
            return 1;
        }

        auto settings = tiny_schema::toml::load("input.toml", binding);
        tiny_schema::toml::write_file(settings, "effective.toml", binding);
        std::cout << settings.steps << " steps at " << settings.temperature << " K\n";
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

`.label()` supplies a display name and `.description()` supplies explanatory
text. Neither changes the TOML key: the rendered heading can say **Simulation
steps**, while users still write `steps = 5000`.

## Run the application

Save the files and build with the [usual setup](../getting-started.md), then run
from the application directory:

```sh
./build/simulation
```

The program prints `5000 steps at 300 K`. Its saved `effective.toml` contains
the values used by this run, including defaults; formatting may differ:

```toml
steps = 5000
temperature = 300.0

[output]
file = "trajectory.xyz"
every = 50
```

## Export the declarations

```sh
./build/simulation --export-schema
```

The program prints `Wrote schema.toml`. This mode works even when `input.toml`
does not exist. `binding.schema()` supplies the declarations; `schema.validate()`
checks them before export. `export_schema()` creates an ordinary value table,
and `exported_schema_schema()` checks that table's format before it is written.

The exported `schema.toml` starts with format information and field declarations.
Here is the `steps` declaration, with the remaining fields omitted from this excerpt:

```toml
format_version = 2
allow_extra_entries = false

[[fields]]
name = "steps"
label = "Simulation steps"
description = "Number of integration steps to run."
unnamed = false
optional = false
min = 1
min_exclusive = false

[fields.default_value]
kind = "Scalar"
value = 1000

[fields.type]
kind = "Int"
```

Notice that its declared default is `1000`, even though the earlier run used
`5000`. The export describes accepted configuration and defaults; `effective.toml`
records one run's values. It also includes the optional `initial_state_file`
declaration even when that key is absent from the input. The output table carries
its own nested field declarations, labels, and descriptions.
Defaults use a tagged representation so nulls can also survive TOML export;
the renderer displays their original values.

## Render the export

From the application directory, using the repository layout from setup:

```sh
python external/tiny_schema++/scripts/render_schema.py schema.toml \
    --output schema.html --title "Simulation settings"
```

This uses the repository's [schema renderer](../../scripts/render_schema.py).
TOML input requires Python 3.11 or newer; no extra Python packages are needed.
Open `schema.html` in a browser. The page contains:

- **Simulation steps**, with the key `steps`, type `Int`, minimum `1`, default
  `1000`, and its description.
- **Temperature**, with type `Float`, an exclusive lower bound of `0.0`, and
  default `300.0`.
- **Initial state**, marked optional, with no default value.
- **Trajectory output**, with an expandable **Table schema** showing the output
  filename and interval, their descriptions, and their defaults.

The HTML contains its styles and needs no server, JavaScript, or external assets.
You can distribute it alongside your application or host it as a static page.

Try changing the output interval's default to `200` and updating its description.
Rebuild the program, export again, and rerun the renderer: both changes appear
in the reference. Changing only `input.toml` leaves the schema reference unchanged.

The same export call works with schemas containing tensors, tagged alternatives,
and recursive references. References stay symbolic, so recursive schemas produce
finite exports. Runtime validator callbacks and construction callbacks are not
exported; describe application rules in field descriptions when users need them.
The export is a documentation format, with no importer for rebuilding a schema.

## Include it in a Sphinx page

The `tiny_schema_sphinx` extension renders the same export directly into a
documentation page. After [enabling the extension](../advanced/schema-export.md#sphinx-extension),
put the export beside your page and include it with a MyST directive:

````markdown
```{tiny-schema} schema.toml
:title: Simulation settings
:name: simulation-settings
```
````

The following reference uses [the export from this example](data/simulation-schema.toml).
Its fields are ordinary Sphinx content: they use the documentation theme, appear
in search, and work in other output formats too. Changing the export causes
Sphinx to rebuild the page.

```{tiny-schema} data/simulation-schema.toml
:title: Simulation settings
:name: simulation-settings
```

## A more complex example

The same directive can document a schema that describes schemas, including
its own export. Follow the meta-schema example for the complete C++ program,
a walkthrough of the recursive structure, and the rendered result:

```{toctree}
:maxdepth: 1

meta-schema
```

## Next steps

See [schema export details](../advanced/schema-export.md) for the versioning and
validation contract and the extension's setup and options.

[Previous: Load a recursive tree](recursive-configurations.md) ·
[Next: Name and reuse schemas](named-definitions.md)
