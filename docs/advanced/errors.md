# Understanding errors

## Errors

Library failures use `tiny_schema::Error`, derived from `std::runtime_error`.
`Config` and bindings collect independent schema-validation failures before throwing
one exception. Each type, bound, or shape diagnostic begins with the failing value's
path, followed by the expected and received value or size. Array indices are zero-based. Literal keys
containing dots or brackets are quoted, for example `groups["water.model"].positions[1]`.

When several values fail validation, the report includes each failure:

```text
Configuration validation failed (3 errors):
  simulation.steps: expected a value >= 1, got 0.
  simulation.positions[0]: expected 3 elements, got 2.
    Expected shape: [*, 3] (* means any length).
  simulation.positions[1][0]: expected a floating-point number, got "bad" (string).
    Expected shape: [*, 3] (* means any length).
```

Reports follow field declaration order and array index order; map and extra keys
are sorted. A missing table or a value of the wrong type produces one diagnostic
for that branch, while sibling validation continues. Shape mismatches still allow
checking the supplied elements. Invalid discriminators skip the unknown payload.

Cross-field validators run only when their table's fields and children have passed
validation, including inserted defaults. Every callback on that table runs, even
after another callback rejects it. A failure in a child skips its parent's validators;
valid sibling tables still run theirs. Invalid schema declarations fail immediately.
Bindings construct application objects only after their schema validation succeeds;
application construction failures and direct converter reads stop at their first
failure.

Automatic binding assignments retain the full input path in conversion errors,
including recursive children and tagged payloads. A custom constructor receives a
`Config` with relative field paths; its exception is nested under the containing
record's input location when invoked through `read()`.

A single failure is reported directly. A short row in
`Field::Float("positions").tensor({Extent::Dynamic, 3})` produces:

```text
positions[1]: expected 3 elements, got 2.
  Expected shape: [*, 3] (* means any length).
```

An inconsistent dimension in a tensor with dynamic extents identifies the first
array that established that dimension's length:

```text
grid[1][0]: expected 2 elements to match grid[0][0], got 3.
  Arrays along this dimension must have the same length.
  Expected shape: [*, *, *] (* means any length).
```

Shape context describes the declaration, not an inferred shape for ragged input.
Explicit extents take precedence over lengths inferred from sibling arrays.
Scalar failures show the offending value, such as
`weights[1][1]: expected a value >= 0, got -0.5.` Strings are escaped and long text
is abbreviated; arrays and tables are summarized by size. Numeric previews preserve
small bounds, such as `1e-08`, without rounding them to zero.

`Config` construction includes the complete validation report in `Error::what()`.
File operations keep the filename as separate context. Exceptions from application
converters and cross-field validators retain their cause and the relevant value or
table location. Use `format_error` to print the full report:

```cpp
try
{
    const auto config = tiny_schema::toml::load<Entry>("entry.toml");
    std::cout << config.value << '\n';
}
catch (const std::exception& error)
{
    std::cerr << format_error(error) << '\n';
}
```

Underlying TOML parser and stream exceptions are included as nested causes
when wrapped by the file helpers. If you call `::toml::parse` yourself, it reports
its own parse exception directly.
