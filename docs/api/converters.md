# Converters

`make_converter<T>()` returns a local converter object. Pass it to a binding's
`.convert_with()`, `Config::get<T>()`, `ValueView::as<T>()`, or `to_value()`.
It does not register a converter or change the default conversion for `T`.

To provide default conversion, specialize `tiny_schema::converter<T>` before
its first use. Both approaches use the same `read`/`write` contract.
An existing record binding can supply those operations; see
[making a binding the default converter](../advanced/converters.md#making-a-binding-the-default-converter)
for inheritance and shared-binding examples.

See [conversion and custom containers](../advanced/converters.md) for complete
examples, element-policy composition, and ownership requirements.

## Callback converters

```{doxygenfunction} tiny_schema::make_converter
```

```{doxygenstruct} tiny_schema::ValueConverter
:members:
```

## Converter contract

```{doxygenconcept} tiny_schema::ValueConverterFor
```

```{doxygenstruct} tiny_schema::converter
```

## Deferred converters

```{doxygenfunction} tiny_schema::defer_converter
```

## Writing values

```{doxygenfunction} tiny_schema::to_value(const T &value, const WriteContext &context)
```

```{doxygenfunction} tiny_schema::to_value(const T &value, const Converter &conversion, const WriteContext &context)
```

## Conversion context

See [per-call application options](../advanced/conversion-context.md) for ownership,
forwarding, and custom converter contracts.

```{doxygenclass} tiny_schema::ReadContext
:members:
```

```{doxygenclass} tiny_schema::WriteContext
:members:
```
