# Exporting schemas

For a complete application with an export mode, sample TOML, and browser-rendering
commands, see [Export and render a schema](../examples/schema-export.md).

## Schema export

`export_schema(schema)` returns an owning `TableValue` describing the declarations.
It includes fields, types, defaults, constraints, labels, descriptions, tagged
alternatives, and named definitions. Optional metadata is omitted when unset.
The result can be inspected with `Config` or written with the ordinary TOML helpers.

Every exported schema table, including nested schemas and named definitions,
contains `format_version`. Its supported value is
`exported_schema_format_version` (currently `1`). `exported_schema_schema()` rejects
missing or unsupported versions at any depth; it does not migrate older formats.

```cpp
const Schema source{
    Field::Int("steps").min(1).label("Steps").description("Number of simulation steps.")};
source.validate();
const auto meta = exported_schema_schema();
const Config exported(export_schema(source), meta);
const Config exported_meta(export_schema(meta), meta);
```

The exporter does not call `schema.validate()` or run validators. Runtime validator
callbacks are omitted because they have no portable value representation. An export
therefore describes declarative constraints, but does not preserve the complete
behavior of a schema with callbacks. There is no schema importer.

The export schema checks the representation's structure: required keys, scalar
kinds, supported type tags, versions, and recursive containers. It does not check
dependent schema semantics, such as a default matching its declared type, a named
reference resolving, or a declaration terminating. Call `source.validate()` to
check the original declaration; table defaults receive full child validation when
applied to a `Config`.

`exported_schema_schema()` uses four named definitions: `schema`, `field`, `type`,
and `tagged`. An array type's `element_type` refers to `type`, a table type's `schema`
refers to `schema`, and `array_element_field` uses `self`. `Field::Any` describes
defaults, `Field::Number` describes bounds, and an array of `Field::Scalar`
describes allowed values. No custom validators implement this recursion.
Each factory call constructs an independent graph; editing one result does not
affect later calls. Ordinary copies of a returned schema still share nested pointers.

Named references export as `{kind = "Ref", name = "..."}`. Collections export
their named schemas in a `definitions` table. Self retains `{kind = "Self"}`;
neither reference unfolds its target during export.

### Rendering an export as HTML

The repository includes a dependency-free Python renderer for inspecting an
export in a browser. Write the exported value with the TOML helper and render
the resulting file:

```bash
python scripts/render_schema.py schema.toml --output schema.html
```

The renderer also accepts JSON. `Self` and named `Ref` types remain symbolic;
named references link to their definition rather than expanding recursively.
