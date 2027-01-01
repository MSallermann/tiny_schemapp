# A more complex example: a schema that describes itself

The [previous example](schema-export.md) generated a reference for application
settings. Now use exactly the same mechanism to document tiny_schema++'s own
schema export format.

`exported_schema_schema()` returns the schema describing that format. Export it,
validate the result against itself, and feed the file to the same Sphinx
directive. The result combines named definitions, recursion, tagged alternatives,
maps, and scalar constraints in one real example.

## Export the meta-schema

This complete program writes `meta-schema.toml`:

```cpp
#include <tiny_schema++/tiny_schema.hpp>

int main()
{
    using namespace tiny_schema;

    const Schema meta = exported_schema_schema();
    meta.validate();
    const Config exported_meta(export_schema(meta), meta);
    tiny_schema::toml::write_file(exported_meta, "meta-schema.toml");
}
```

`meta` describes what an exported schema may contain. `export_schema(meta)`
turns those declarations into a value table. Passing that table and `meta` to
`Config` checks that the export follows the very format it describes.

After [enabling the Sphinx extension](../advanced/schema-export.md#sphinx-extension), include
the result in a MyST page:

````markdown
```{tiny-schema} meta-schema.toml
:title: Exported schema format
:name: exported-schema-format
```
````

This page uses a [saved export from the program above](data/meta-schema.toml).
Sphinx reads that file during the documentation build.

## How to read the reference

The root describes one exported schema table. Its `fields` entry is an
`Array<Ref(field)>`: a list of field declarations. Follow `Ref(field)` to the
named `field` definition, then its `type` entry to `Ref(type)`.

The `type` definition is tagged by `kind`. For example, `kind = "Array"`
requires `element_type`, which points back to `type`; `kind = "Table"` requires
`schema`, which points to `schema`. These links describe arrays of arrays,
tables containing arrays, and other nested types without repeating their
declarations indefinitely.

| Definition | Describes |
| --- | --- |
| `schema` | A schema's fields, extra-entry policy, optional tagged alternatives, and named definitions. |
| `field` | A field's name, type, presence, defaults, bounds, and other metadata. |
| `type` | The alternatives selected by `kind`, such as `Int`, `Scalar`, `Array`, `Table`, and `Ref`. |
| `tagged` | A discriminator key and a map from tag values to schema declarations. |
| `default_value` | A tagged value tree preserving scalar, array, table, and null defaults. |

There are several other details to explore:

- In `field`, `array_element_field` links through `Self` to the containing
  `field` definition. Array elements can have their own field constraints.
- Bounds use `Scalar<Float | Int>`, while `allowed_values` accepts all four
  scalar kinds. `default_value` links to its own recursive definition: `Null`
  has no payload, `Scalar` carries a value, and `Array` and `Table` contain
  more encoded defaults. This preserves nulls when the export is written as TOML.
- `definitions` and `alternatives` are maps: their tables allow arbitrary keys,
  with each entry constrained by a named schema reference.
- Every schema table requires `format_version`, whose allowed value is `2`.

The root and the named `schema` definition describe the same structure. The
root is the entry point; the named definition gives recursive links a target.

## Render the result

Follow the reference links below to move between the declarations. Each named
definition is rendered once, so the recursive structure remains finite. Links
open the relevant sections automatically; use **Expand all** to see everything,
or open just one definition or alternative at a time.

```{tiny-schema} data/meta-schema.toml
:title: Exported schema format
:name: exported-schema-format
```
