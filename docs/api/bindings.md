# Bindings and mappings

Record bindings pair a schema with object conversion. A field mapping selects
access, conversion, and loading behavior for one member. Use the factories below
and let `auto` retain the resulting policy types.

See [binding application objects](../advanced/bindings.md) for examples and
[config-aware member loading](../advanced/member-loading.md) for application helpers.

## RecordBinding

```{doxygenclass} tiny_schema::RecordBinding
:members:
```

## FieldMapping

```{doxygenclass} tiny_schema::FieldMapping
:members:
```

## Mapping factories

```{doxygenfunction} tiny_schema::member
```

```{doxygenfunction} tiny_schema::property
```

```{doxygenfunction} tiny_schema::element
```

## Binding factories

```{doxygenfunction} tiny_schema::bind()
```

```{doxygenfunction} tiny_schema::bind(Schema)
```

## TaggedBinding

```{doxygenclass} tiny_schema::TaggedBinding
:members:
```

```{doxygenfunction} tiny_schema::tagged
```

## Tagged storage

`tagged<ValueType>(key, storage)` uses the explicit adapter;
`tagged<ValueType>(key)` uses `tagged_storage<ValueType>`. The supplied adapters
support `std::any`, `std::variant`, and `std::unique_ptr<Base>`. See
[storage contracts and selection](../advanced/tagged.md#custom-storage-adapters).
The [custom storage example](../examples/type-erasure.md#use-an-application-wrapper) implements both the
owning wrapper and its adapter in full.

```{doxygenstruct} tiny_schema::tagged_storage
:members:
```
