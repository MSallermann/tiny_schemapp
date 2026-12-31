# Loading and saving TOML

## TOML I/O

The TOML-facing helpers live in `tiny_schema::toml`. The underlying toml++
types and parser remain in the global `::toml` namespace.

### Loading

| Helper | Result |
| --- | --- |
| `tiny_schema::toml::from_file(filename)` | Parse a file into a `TableValue`, without schema validation. |
| `tiny_schema::toml::to_raw_parameters(table)` | Convert a `toml::table` to a `TableValue`. |
| `tiny_schema::toml::load(filename, binding)` | Parse and validate through a record or tagged binding; infer the result type. |
| `tiny_schema::toml::load<T>(filename)` | Parse, validate using `T::schema()`, and read through `converter<T>`. |
| `tiny_schema::toml::load<T>(filename, schema, conversion)` | Parse, validate with an explicit schema, and use a local converter. |

Use `load(filename, binding)` when a binding supplies the complete input contract.
Its root validators run once during loading. The overload accepting an explicit
schema and converter enforces both contracts independently; they may differ.
Nested child bindings likewise check their own schemas, which can differ from
the enclosing field declarations.

For TOML already in memory:

```cpp
const auto raw = tiny_schema::toml::to_raw_parameters(::toml::parse("steps = 1000"));
const Config config(raw, {Field::Int("steps").min(1)}, "input text");
```

For another input format, implement a parser that produces `TableValue`, then
use the same schema and validation API.

### Writing

The output helpers use default or explicit converters and require a table at the
root. They accept `TableValue`, `Config`, and application types with a table-producing
converter:

| Helper | Result |
| --- | --- |
| `tiny_schema::toml::to_table(values)` | An independent `toml::table` to inspect or modify. |
| `tiny_schema::toml::to_string(values)` | A formatted TOML string. |
| `tiny_schema::toml::write_file(values, filename)` | Create or overwrite a file; throw on open, write, or close failure. |

Writing raw values does not perform schema validation. Writing a `Config`
includes its normalized values and defaults, including those in nested tables.
Writing a domain object uses `converter<T>`, including external specializations.
The default domain converter uses `to_config()` when available. Supply a local
converter with `to_table(value, conversion)`, `to_string(value, conversion)`, or
`write_file(value, filename, conversion)`.

All supported shapes can be written: scalars, nested arrays, tables, arrays of
tables, and maps. Scalar types and array order are preserved. Comments, original
formatting, and original table-key order are not retained.

File writing finishes conversion and any converter validation before
opening the destination. Conversion or validation failures therefore leave an
existing file untouched. Writing does not create parent directories and is not
atomic: an I/O failure may leave a partial file. File errors include the filename
and retain the underlying exception as a nested cause.
