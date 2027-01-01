# 19. Name and reuse schemas

Suppose a TOML file records the contents of a directory: file names, their sizes
in bytes, and any subdirectories. We want to load that inventory and calculate
the total size of all its files, including files in nested folders.

For this input, the answer is `100 + 200 + 300 = 600` bytes:

```text
(root)
├── README.md          100 bytes
└── src/
    ├── main.cpp       200 bytes
    └── include/
        └── config.hpp 300 bytes
```

The program uses the sizes recorded in TOML; it does not inspect or create these
files on disk.

## input.toml

```toml
[files."README.md"]
bytes = 100

[folders.src.files."main.cpp"]
bytes = 200

[folders.src.folders.include.files."config.hpp"]
bytes = 300
```

Every folder has two maps: `files` holds file metadata, and `folders` holds
subfolders. Map keys supply the names, such as `README.md` and `src`. The quoted
file names keep their dots inside the key. A missing map means it is empty.

## What the named definitions describe

We need just two table shapes:

| Schema name | Fields | Where it is used |
| --- | --- | --- |
| `file` | `bytes`, a nonnegative integer | Each entry in a folder's `files` map |
| `folder` | `files` and `folders`, both maps | The root directory and every subfolder |

`Schema::Definitions("folder", ...)` collects these definitions and chooses
`folder` as the root. Inside that definition, `Schema::ref("file")` says that
each file entry must follow the `file` schema. `Schema::ref("folder")` sends
subfolder entries back to the same folder definition, at any depth.

The names identify schemas in C++; they do not add wrapper tables to the input.
That is why `input.toml` starts with the root folder's contents rather than a
`[folder]` table. The definitions are local to this schema, not a global registry.

## main.cpp

```cpp
#include <tiny_schema++/tiny_schema.hpp>
#include <cstdint>
#include <iostream>
#include <map>
#include <string>

struct FileInfo
{
    std::int64_t bytes;
};

struct Folder
{
    std::map<std::string, FileInfo> files;
    std::map<std::string, Folder> folders;
};

std::int64_t total_bytes(const Folder& folder)
{
    std::int64_t total = 0;
    for (const auto& [name, file] : folder.files)
        total += file.bytes;
    for (const auto& [name, child] : folder.folders)
        total += total_bytes(child);
    return total;
}

int main()
{
    using namespace tiny_schema;

    try
    {
        const auto schema = Schema::Definitions("folder", {
            {"file", Schema{
                Field::Int("bytes").min(0)}},
            {"folder", Schema{
                Field::Map("files", Schema::ref("file"))
                    .default_value(make_table_value({})),
                Field::Map("folders", Schema::ref("folder"))
                    .default_value(make_table_value({}))}}
        });

        auto file_binding = bind<FileInfo>(schema.definition("file"))
            .field("bytes", &FileInfo::bytes);

        auto folder_binding = bind<Folder>(schema)
            .field("files", member(&Folder::files).convert_with(file_binding))
            .field("folders", &Folder::folders);

        auto inventory = tiny_schema::toml::load("input.toml", folder_binding);
        std::cout << "Total: " << total_bytes(inventory) << " bytes\n";
        tiny_schema::toml::write_file(inventory, "effective.toml", folder_binding);

        auto restored = tiny_schema::toml::load("effective.toml", folder_binding);
        std::cout << "Reloaded: " << total_bytes(restored) << " bytes\n";

        const Config exported(export_schema(schema), exported_schema_schema());
        tiny_schema::toml::write_file(exported, "schema.toml");
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

Build and run with the [usual setup](../getting-started.md).

## How the bindings use the definitions

`schema` has `folder` as its root. `schema.definition("file")` selects the
existing `file` definition as another root, retaining the same collection of
names. This gives `bind<FileInfo>()` the schema for one file's metadata.

Because both bindings receive an existing schema, `.field("bytes", ...)` and
the other mappings use fields already declared there. Their checks and defaults
come from the schema; the mappings say which C++ members hold the values.

For the `files` map, `.convert_with(file_binding)` converts each entry to or from
`FileInfo`. For the `folders` map, the entries are `Folder` objects, so the record
binding automatically reuses itself for those entries. The named reference tells
the **schema** how to validate subfolders; the recursive member mapping tells the
**binding** how to build and save their C++ objects.

`make_table_value({})` supplies an empty table as the default for each map. In C++,
that becomes an empty `std::map`. An empty `folders` map ends a branch of the tree.

## Result

The program prints:

```text
Total: 600 bytes
Reloaded: 600 bytes
```

`effective.toml` describes the same files. The leaf folder, `include`, now has
an explicit empty `folders` map:

```toml
[files."README.md"]
bytes = 100

[folders.src.files."main.cpp"]
bytes = 200

[folders.src.folders.include]
folders = {}

[folders.src.folders.include.files."config.hpp"]
bytes = 300
```

Table order and formatting may differ. Saving and reloading preserves the same
inventory.

## Try changing the input

Change `config.hpp` to `bytes = -1`: loading reports
`folders.src.folders.include.files["config.hpp"].bytes`. The `file` schema applies
wherever it is referenced, even several folders deep.

An empty `input.toml` is also valid: both maps default to empty tables, and the
total is zero. Add more nested folders to the input and the same schema and
binding continue to work without additional declarations.

A misspelled reference, such as `Schema::ref("missing")`, is a different kind of
error: the schema is invalid. Binding construction checks the definitions and
rejects it before any input is read.

## Inspect the named schemas

The program also exports `schema.toml`. As in the
[previous example](schema-export.md), render it from the application directory:

```sh
python external/tiny_schema++/scripts/render_schema.py schema.toml \
    --output schema.html --title "File inventory"
```

The HTML's **Named definitions** section contains `file` and `folder`.
`Ref(file)` and `Ref(folder)` link to those definitions. The recursive folder
schema stays finite because the export records a reference by name rather than
expanding subfolders forever.

Here only `Folder` refers back to itself. For two different C++ types that refer
back to one another, named schemas work the same way, but their bindings need
`defer_converter<T>()` to avoid initializing each other recursively. See
[named definitions and mutual recursion](../advanced/recursion.md#named-definitions-and-mutual-recursion)
for that extension.

[Previous: Export and render a schema](schema-export.md) ·
[Next: Build values from application objects](value-builders.md)
