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

Scalars, nested arrays, tables, arrays of tables, and maps can be written.
Scalar types and array order are preserved. Comments, original formatting, and
original table-key order are not retained.
Keys and string values emitted to TOML must contain valid UTF-8. Invalid byte sequences throw
`Error` with their location before formatting or opening an output file.

TOML has no null literal. A table entry containing `Null` is omitted, including
one produced by an empty `std::optional<T>`. A null array element throws `Error`;
it is not removed or replaced. See [optional values](values.md#optional-values)
for the distinction between absent keys and explicit nulls in memory.

This omission policy is why fields cannot combine `.optional()` with a default:
an empty value could otherwise disappear when saved and become the default when
reloaded. A defaulted typed field such as `Field::Int("count").default_value(5)`
rejects an empty `std::optional<int>` during binding validation, before TOML
writing. See [defaults and absence](schemas.md#defaults-and-absence).
`Field::Any` accepts raw nulls even with a default, so its callers must account
for this omission behavior themselves.

File writing finishes conversion and any converter validation before
opening the destination. Conversion or validation failures therefore leave an
existing file untouched. Writing does not create parent directories and is not
atomic: an I/O failure may leave a partial file. File errors include the filename
and retain the underlying exception as a nested cause.
