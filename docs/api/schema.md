# Schemas and fields

See [schemas and validation](../advanced/schemas.md) for field declarations, defaults,
and constraints, and [recursive configurations](../advanced/recursion.md) for references.

## Schema

The [named definitions example](../examples/named-definitions.md) demonstrates
`Schema::Definitions`, `Schema::ref`, and selecting another root with `.definition()`.
Use [`Schema::deep_copy()`](../advanced/schemas.md#copying-and-editing-schemas)
to edit nested declarations independently of their source.

```{doxygenstruct} tiny_schema::Schema
:members:
```

## Field

```{doxygenstruct} tiny_schema::Field
:members:
```

## Type

```{doxygenstruct} tiny_schema::Type
:members:
```

## Extent

```{doxygenstruct} tiny_schema::Extent
:members:
```

## Type descriptors

```{doxygenstruct} tiny_schema::SingleType
:members:
```

```{doxygenstruct} tiny_schema::ScalarType
:members:
```

```{doxygenstruct} tiny_schema::AnyType
:members:
```

```{doxygenstruct} tiny_schema::ArrayType
:members:
```

```{doxygenstruct} tiny_schema::TableType
:members:
```

```{doxygenstruct} tiny_schema::TaggedTableType
:members:
```

```{doxygenstruct} tiny_schema::RefType
:members:
```

```{doxygenstruct} tiny_schema::FloatKind
:members:
```

```{doxygenstruct} tiny_schema::IntKind
:members:
```

```{doxygenstruct} tiny_schema::BoolKind
:members:
```

```{doxygenstruct} tiny_schema::StringKind
:members:
```

```{doxygenstruct} tiny_schema::NoNameTag
:members:
```

```{doxygentypedef} tiny_schema::SingleParameterKind
```

```{doxygenvariable} tiny_schema::no_name
```

## Schema export

See the [export and rendering example](../examples/schema-export.md) for a complete
program, and [exporting schemas](../advanced/schema-export.md) for the serialized format.

```{doxygenfunction} tiny_schema::exported_schema_schema()
```

```{doxygenfunction} tiny_schema::export_schema(const Schema &schema)
```

```{doxygenvariable} tiny_schema::exported_schema_format_version
```
