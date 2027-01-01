# 22. Share context across independent components

A print job contains posters with an image filename and physical dimensions.
The geometry component stores lengths in metres; the file component stores
absolute paths. Neither component knows about the other or about print jobs.
Each supplies a converter and its own option type.

At the application boundary, one `ReadContext` supplies both the input units and
the directory for resolving filenames. One `WriteContext` supplies the output
units and the directory for making filenames relative. The same binding can
produce several exports by changing those options independently.

The example only reads and writes configuration: it does not open the images or
print anything. Image files do not need to exist to run it.

## configs/job.toml

Lengths in this input are in centimetres. Image paths are relative to `configs/`.
The application selects these conventions when it loads the file.

```toml
[[posters]]
image = "images/photo.png"
width = 20.0
height = 30.0

[[posters]]
image = "images/label.png"
width = 10.0
height = 15.0
```

## main.cpp

The two namespaces represent components that could live in separate libraries.
Each converter queries only its own options. No common application-options
struct, inheritance, or registration is needed.

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace geometry
{
struct Length { double metres = 0.0; };
struct Units { double metres_per_unit = 1.0; };

double scale(const Units* units)
{
    const double result = units ? units->metres_per_unit : 1.0;
    if (!(result > 0.0) || !std::isfinite(result))
        throw tiny_schema::Error("Length units require a finite positive scale");
    return result;
}

auto conversion()
{
    using namespace tiny_schema;
    return make_converter<Length>(
        [](ValueView input, const ReadContext& context) {
            return Length{input.as<double>() * scale(context.get_if<Units>())};
        },
        [](const Length& length, const WriteContext& context) {
            return to_value(length.metres / scale(context.get_if<Units>()));
        });
}
} // namespace geometry

namespace files
{
struct File { std::filesystem::path absolute_path; };
struct Paths { std::filesystem::path base_directory; };

auto conversion()
{
    using namespace tiny_schema;
    namespace fs = std::filesystem;
    return make_converter<File>(
        [](ValueView input, const ReadContext& context) {
            const auto* paths = context.get_if<Paths>();
            const auto base = paths ? paths->base_directory : fs::current_path();
            return File{fs::absolute(base / input.as<std::string>()).lexically_normal()};
        },
        [](const File& file, const WriteContext& context) {
            if (const auto* paths = context.get_if<Paths>())
            {
                const auto base = fs::absolute(paths->base_directory).lexically_normal();
                const auto relative = file.absolute_path.lexically_relative(base);
                if (relative.empty())
                    throw Error("Image path cannot be made relative to the output directory");
                return to_value(relative.generic_string());
            }
            return to_value(file.absolute_path.generic_string());
        });
}
} // namespace files

struct Poster
{
    files::File image;
    geometry::Length width;
    geometry::Length height;
};

struct PrintJob
{
    std::vector<Poster> posters;
};

tiny_schema::RecordBinding<PrintJob> make_job_binding()
{
    using namespace tiny_schema;
    const auto length = geometry::conversion();
    const auto poster = bind<Poster>()
        .field(Field::String("image"),
               member(&Poster::image).convert_with(files::conversion()))
        .field(Field::Float("width").greater_than(0.0),
               member(&Poster::width).convert_with(length))
        .field(Field::Float("height").greater_than(0.0),
               member(&Poster::height).convert_with(length));
    return bind<PrintJob>()
        .field(Field::Table("posters", poster.schema()).array(),
               member(&PrintJob::posters).convert_with(poster));
}

int main()
{
    using namespace tiny_schema;
    try
    {
        const auto binding = make_job_binding();
        const geometry::Units centimetres{0.01};
        const geometry::Units millimetres{0.001};
        const files::Paths input_paths{"configs"};
        const ReadContext input_context{centimetres, input_paths};
        const auto job = tiny_schema::toml::load("configs/job.toml", binding, input_context);

        const auto& first = job.posters.at(0);
        std::cout << first.width.metres << " m x " << first.height.metres << " m\n";

        std::filesystem::create_directories("export/previews");
        const files::Paths output_paths{"export"};
        const WriteContext output_context{centimetres, output_paths};
        tiny_schema::toml::write_file(job, "export/job-cm.toml", binding, output_context);

        // Change units; the file converter still receives output_paths.
        const auto mm_context = output_context.with(millimetres);
        tiny_schema::toml::write_file(job, "export/job-mm.toml", binding, mm_context);

        // Change the output directory; geometry still receives millimetres.
        const files::Paths preview_paths{"export/previews"};
        const auto preview_context = mm_context.with(preview_paths);
        tiny_schema::toml::write_file(
            job, "export/previews/job-mm.toml", binding, preview_context);

        // Reload with the conventions used for that particular export.
        const auto restored = tiny_schema::toml::load(
            "export/previews/job-mm.toml", binding,
            ReadContext{millimetres, preview_paths});
        std::cout << "Reloaded " << restored.posters.size() << " posters\n";
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

## Run and compare the exports

Create `configs/job.toml` as shown above and build with the
[usual setup](../getting-started.md). Run from the directory containing `configs/`:

```sh
./build/simulation
```

The program prints:

```text
0.2 m x 0.3 m
Reloaded 2 posters
```

`export/job-cm.toml` contains the same physical sizes as the input. Its image
paths account for the new location of the configuration file:

```toml
[[posters]]
image = "../configs/images/photo.png"
width = 20.0
height = 30.0

[[posters]]
image = "../configs/images/label.png"
width = 10.0
height = 15.0
```

Key order and floating-point formatting may differ. Compare the first poster
across the three exports:

| File | `width` | `height` | `image` |
| --- | --- | --- | --- |
| `export/job-cm.toml` | `20.0` | `30.0` | `../configs/images/photo.png` |
| `export/job-mm.toml` | `200.0` | `300.0` | `../configs/images/photo.png` |
| `export/previews/job-mm.toml` | `200.0` | `300.0` | `../../configs/images/photo.png` |

All three describe the same `PrintJob`. The binding and object are reused for
every write. The options select only how the application values are represented.
The file converter uses lexical path operations, so it does not resolve symlinks
or check whether an image exists.

## What makes the components independent?

`ReadContext` and `WriteContext` each hold a collection of borrowed objects,
looked up by exact C++ type. `geometry::Units` and `files::Paths` are independent
keys, even though both travel through the same conversion. The geometry converter
never inspects `files::Paths`, and the file converter never inspects
`geometry::Units`. Adding, for example, a colour converter with its own
`ColourOptions` would only require adding those options at the call site; the
existing converters would remain unchanged.

Context flows from the job binding through the vector and poster binding to
each member converter. tiny_schema supplies that forwarding for its bindings
and containers. A custom converter that delegates to another conversion must
pass the context explicitly. These leaf converters delegate only ordinary
numbers and strings, which do not need application options.

`with(millimetres)` replaces the handle for `geometry::Units` and preserves the
handle for `files::Paths`. The next `with(preview_paths)` replaces only the path
options. Both original contexts remain unchanged. The same operation works on
`ReadContext`: a file-loading wrapper can override its base directory while
preserving a caller's units, registry, or other services. The
[previous example](configuration-wrappers.md) uses this when opening a nested
configuration file.

The options remain owned by the caller. Every option object, including an
override, must outlive the context and its uses. These local variables remain
alive through all conversions; neither binding nor converted objects retain
the context. Options may be noncopyable services as well as small settings
structs, and they are exposed through const pointers.

## Defaults and validation

Each component chooses what a missing option means. Here lengths default to
metres. File input defaults to the process's current directory, and file output
defaults to absolute paths. A component that requires a service can instead
throw a descriptive `Error` when `get_if<Service>()` returns `nullptr`.

The schema checks that dimensions are positive. The geometry converter separately
checks that its unit scale is finite and positive; try changing `centimetres`
to `{0.0}` to see an error associated with a poster's dimension. Context does not
change the schema or its defaults.

Units are an external convention in this example: the saved numbers do not
identify their units. Reload each file with the matching options, as the program
does for the preview export. A format that must explain its own units should
store a unit field and have application conversion code interpret it.

For all entry points, callback signatures, and lifetime rules, see
[per-call application options](../advanced/conversion-context.md).

[Previous: Give an application type a configuration wrapper](configuration-wrappers.md) ·
[Next: Advanced guide](../advanced/index.md)
