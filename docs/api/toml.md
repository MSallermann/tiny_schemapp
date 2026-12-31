# TOML adapters

All names on this page live in `tiny_schema::toml`. See
[loading and saving TOML](../advanced/toml.md) for examples and file-writing behavior.

## Parsing and loading

```{doxygenfunction} tiny_schema::toml::to_raw_parameters(const ::toml::table &tbl)
```

```{doxygenfunction} tiny_schema::toml::from_file(const std::string_view filename)
```

```{doxygenfunction} tiny_schema::toml::load(std::string_view filename, const Schema &schema, const Conversion &conversion={})
```

```{doxygenfunction} tiny_schema::toml::load(std::string_view filename)
```

```{doxygenfunction} tiny_schema::toml::load(std::string_view filename, const RecordBinding< T > &binding)
```

```{doxygenfunction} tiny_schema::toml::load(std::string_view filename, const TaggedBinding< ValueType, Storage > &binding)
```

## Formatting and writing

```{doxygenfunction} tiny_schema::toml::to_table(const TableValue &values)
```

```{doxygenfunction} tiny_schema::toml::to_table(const T &value, const Conversion &conversion={})
```

```{doxygenfunction} tiny_schema::toml::to_string(const T &value, const Conversion &conversion={})
```

```{doxygenfunction} tiny_schema::toml::write_file(const T &value, std::string_view filename, const Conversion &conversion={})
```
