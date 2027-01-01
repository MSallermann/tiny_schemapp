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
`exported_schema_format_version` (currently `2`). `exported_schema_schema()` rejects
missing or unsupported versions at any depth; it does not migrate older formats.
Regenerate version 1 exports with the current library before rendering them.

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

`exported_schema_schema()` uses five named definitions: `schema`, `field`, `type`,
`tagged`, and `default_value`. An array type's `element_type` refers to `type`, a table type's `schema`
refers to `schema`, and `array_element_field` uses `self`. `Field::Any` describes
scalar default payloads, `Field::Number` describes bounds, and an array of `Field::Scalar`
describes allowed values. No custom validators implement this recursion.
Each factory call constructs an independent graph; editing one result does not
affect later calls. Ordinary copies of a returned schema still share nested pointers.

Named references export as `{kind = "Ref", name = "..."}`. Collections export
their named schemas in a `definitions` table. Self retains `{kind = "Self"}`;
neither reference unfolds its target during export.

### Defaults that survive TOML

An exported field's `default_value` is a tagged value tree. This preserves the
difference between no default and a null default, and keeps nulls inside arrays
and tables. Ordinary TOML writing omits null table entries and cannot write null
array elements, so writing defaults as raw values would lose information.

| `kind` | Payload |
| --- | --- |
| `Null` | No payload. |
| `Scalar` | `value`: the original string, boolean, integer, or floating-point value. |
| `Array` | `items`: an array of encoded defaults. |
| `Table` | `entries`: a map from application keys to encoded defaults. |

For example, `default_value = {kind = "Null"}` represents an explicit null default;
`default_value = {kind = "Scalar", value = 100}` represents the integer `100`.
The renderers decode these trees and show ordinary values such as `null`, `100`,
or `{"items": [null, 3]}`. Application tables containing keys such as `kind` are
preserved inside `entries` and cannot be mistaken for encoding metadata.

### Rendering an export as HTML

The repository includes a dependency-free Python renderer for inspecting an
export in a browser. Write the exported value with the TOML helper and render
the resulting file:

```bash
python scripts/render_schema.py schema.toml --output schema.html
```

The renderer also accepts JSON. `Self` and named `Ref` types remain symbolic;
references link to their targets in the active schema namespace rather than
expanding recursively. Nested definition collections and map value schemas are
included. Field names, labels, and descriptions are displayed as literal text.
To copy the renderer outside the repository, place `scripts/render_schema.py`
and `python/tiny_schema_export.py` together in the destination directory.

## Sphinx extension

The repository also provides `python/tiny_schema_sphinx.py`, a reusable Sphinx
extension. It renders exported schemas as native documentation content, with
the site's theme and search indexing. Breathe can continue rendering the C++
API alongside it; the schema directive does not require Breathe or Doxygen.
See the {ref}`rendered application example <simulation-settings>` and the more
complex [meta-schema example](../examples/meta-schema.md), which documents the export
format itself using named definitions, recursive links, and tagged types.

### Enable it

Use Python 3.11 or newer and install Sphinx. For Markdown pages, install
`myst-parser` as well. If your application vendors tiny_schema++ under
`external/tiny_schema++` and keeps its documentation in `docs/`, add this to
`docs/conf.py`:

```python
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "external" / "tiny_schema++" / "python"))

extensions = ["myst_parser", "tiny_schema_sphinx"]
```

Add these entries to your existing `extensions` list if you already have one.
You can also copy `tiny_schema_sphinx.py`, `tiny_schema_export.py`, and their sibling
`tiny_schema_sphinx_assets/` directory into your own Sphinx extension directory.

### Include an export

Run your application's schema export command before building the documentation.
For example, save its output as `docs/generated/settings-schema.toml`. In a
MyST Markdown page:

````markdown
```{tiny-schema} /generated/settings-schema.toml
:title: Supported settings
:name: supported-settings
```
````

The equivalent reStructuredText directive is:

```rst
.. tiny-schema:: /generated/settings-schema.toml
   :title: Supported settings
   :name: supported-settings
```

| Argument or option | Meaning |
| --- | --- |
| File argument | Path relative to the page. A leading `/` makes it relative to the Sphinx source directory. Use `.json` for JSON; other extensions are read as TOML. |
| `:title:` | Heading for the reference; defaults to `Configuration reference`. |
| `:name:` | Optional Sphinx reference label, such as `supported-settings`. |

Link to the reference with `` {ref}`supported-settings` `` in MyST, or
`` :ref:`supported-settings` `` in reStructuredText. You can include more than
one schema on a page; give each named inclusion a different label.

The directive shows field labels and keys, descriptions, presence rules,
defaults, bounds, allowed values, scalar kind sets, array and tensor constraints,
nested tables, map entries, tagged alternatives, and named definitions. `Self`
links to the containing schema; named references link to their definition in the
active namespace. Local definition collections replace the inherited namespace,
just as they do during validation. Recursive references remain links rather than
expanding their targets. Default and allowed values use JSON-style notation to
distinguish strings, booleans, integers, and floating-point values.

Exported text is displayed literally. Descriptions are plain text, so embedded
HTML or documentation directives are not executed.

HTML references use compact field rows and expandable tables, alternatives, and
named definitions. Field names are permalinks. The navigation above each schema
links to its fields and definitions; following a reference opens the enclosing
sections automatically. **Expand all** and **Collapse all** apply to that schema
reference, and printing expands all declarations. The extension supplies scoped
styles that inherit the theme's colors and a small navigation script. Disclosures
also work without JavaScript; expand them manually when following links in that
case. Sphinx search still indexes their contents. Other output formats, including
text and LaTeX, render the full expanded content from the same standard nodes.

The input file is registered as a build dependency, so editing it rebuilds the
including page. The extension reads the export; it does not compile or run your
application. If you use `sphinx-autobuild` and keep exports outside its watched
source directories, add that directory with `--watch`.

Missing files, malformed exports, unsupported format versions, and unresolved
named references produce diagnostics at the directive's source location. Use
Sphinx's `-W` option to make them fail the build. The extension checks structure
and reference links, not application semantics; continue calling
`schema.validate()` before exporting.
