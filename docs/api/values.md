# Configurations, values, and builders

See [reading and constructing values](../advanced/values.md) for usage and ownership,
and [understanding errors](../advanced/errors.md) for diagnostic handling.

## Config

```{doxygenstruct} tiny_schema::Config
:members:
```

## Value

```{doxygenstruct} tiny_schema::Value
:members:
```

## ValueView

```{doxygenclass} tiny_schema::ValueView
:members:
```

## ArrayView

```{doxygenclass} tiny_schema::ArrayView
:members:
```

## TableView

```{doxygenclass} tiny_schema::TableView
:members:
```

## Tensor

```{doxygenclass} tiny_schema::Tensor
:members:
```

## Storage types

```{doxygentypedef} tiny_schema::Scalar
```

```{doxygentypedef} tiny_schema::ArrayValue
```

```{doxygentypedef} tiny_schema::TableValue
```

```{doxygenstruct} tiny_schema::Null
```

## Value builders

```{doxygenstruct} tiny_schema::TableEntry
:members:
```

```{doxygenfunction} tiny_schema::make_tensor(const std::array< std::size_t, Rank > &shape, Getter &&getter, const WriteContext &context)
```

```{doxygenfunction} tiny_schema::make_tensor(std::span< T, Extent > buffer, const std::array< std::size_t, Rank > &shape, const std::array< std::size_t, Rank > &strides, const WriteContext &context)
```

```{doxygenfunction} tiny_schema::make_tensor(std::span< T, Extent > buffer, const std::array< std::size_t, Rank > &shape, const WriteContext &context)
```

```{doxygenfunction} tiny_schema::make_table(std::initializer_list< TableEntry > entries)
```

```{doxygenfunction} tiny_schema::make_table_value(std::initializer_list< TableEntry > entries)
```

```{doxygenfunction} tiny_schema::make_array(std::size_t size, Getter &&getter, const WriteContext &context)
```

## Errors

```{doxygenclass} tiny_schema::Error
:members:
```

```{doxygenfunction} tiny_schema::format_error
```
