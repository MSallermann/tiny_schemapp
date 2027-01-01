# Reading and constructing values

## Reading validated values

Use `config.get<T>(name)` to choose the destination type, or `config[name]` to
inspect a borrowed value. Both use the same converters as binding fields.

| Method | Result |
| --- | --- |
| `get<T>(name)` | An owning value of `T`, using `converter<T>`. |
| `get<T>(name, conversion)` | An owning value using an explicit converter. |
| `operator[](name)` | A checked, borrowed `ValueView`. |
| `contains(name)` | Whether a field is present after defaults have been applied. |
| `at(name)`, `values()` | Low-level access to stored `Value` and `TableValue` objects. |

Default converters support scalars, `std::optional<T>`, `std::vector`, `std::array`,
string-keyed `std::map` and `std::unordered_map`, `Tensor<T, Rank>`, `Value`,
`Scalar`, and `Config`.
Arrays and maps compose recursively. Standard containers are optional destination
types, not a requirement for application storage. Add another destination with a
[custom converter](converters.md#custom-converters-and-containers):

```cpp
auto steps = config.get<int>("steps");
auto samples = config.get<std::vector<double>>("samples");
auto matrix = config.get<Tensor<double, 2>>("matrix");
auto atoms = config.get<AtomList>("atoms"); // Application-provided converter.
```

Use `std::string` when reading strings. `get<Config>(name)` returns an owning
child configuration containing its normalized values, including defaults.

For raw values, use `ValueView(value, path).as<T>()`. This uses the same converters
without applying a schema or its defaults. The source value must outlive the view.

### Optional values

`converter<std::optional<T>>` is built in. It reads a non-null value through the
converter for `T`, and reads `Null` as `std::nullopt`. Writing a populated optional
converts its contained value; writing an empty one produces `Value{Null{}}`.
An explicit element converter also works, for example
`config.get<std::optional<Child>>("child", child_binding)`.

`Config::get<std::optional<T>>()` additionally handles a missing key. After
schema validation and default insertion, these cases remain distinct:

| Stored entry | `config.contains("key")` | `config.get<std::optional<T>>("key")` |
| --- | --- | --- |
| Key absent | `false` | `std::nullopt` |
| Key present with `Null` | `true` | `std::nullopt` |
| Key present with a non-null value | `true` | A populated optional, if conversion succeeds |

For example:

```cpp
const Schema schema{Field::String("file").optional()};
const Config absent({}, schema);
const Config empty(make_table({{"file", Value{Null{}}}}), schema);

auto first = absent.get<std::optional<std::string>>("file"); // std::nullopt
auto second = empty.get<std::optional<std::string>>("file"); // std::nullopt
// absent.contains("file") is false; empty.contains("file") is true.
```

`.optional()` allows both an absent key and an explicit null in the schema.
A default instead fills an absent key; typed fields with defaults reject explicit
nulls. `.optional()` and defaults cannot be combined. See the
[required, optional, and defaulted field table](schemas.md#defaults-and-absence).
Looking up an absent key with `config["key"]` or a
`TableView` still throws, even if the intended conversion is to an optional.

For ordinary member mappings, an absent key skips assignment and keeps the
member's initial value from `T{}` or `.initialize()`. An explicit null is present,
so it assigns `std::nullopt` to an optional member. A `.load_from()` callback
handles its own loading policy. See the [optional field example](../examples/optional-fields.md)
for a complete binding and [TOML writing](toml.md#writing) for how nulls are saved.

### Borrowed value views

Views provide checked access and iteration without exposing storage containers:

```cpp
for (auto value : config["samples"].as_array())
    consume(value.as<double>());

for (auto [key, value] : config["weights"].as_table())
    consume_weight(key, value.as<double>());

auto count = config["output"].as_table()["every"].as<int>();
```

`ValueView::as<T>(conversion)` uses the same contract as `Config::get<T>`.
`ArrayView` has `size()`, `empty()`, checked `at(index)` / `operator[]`, and
iteration. `TableView` additionally has `contains(key)`; iteration yields
`{key, value}` entries. Missing keys, wrong shapes, bounds errors, and scalar
conversion failures throw `Error` with path context. `ValueView::value()` exposes
the underlying `const Value&` when low-level interoperability is needed.

Views, their iterators, and table keys borrow the source `Value` or `Config`.
Keep that owner alive and do not replace its storage while using them. Creating
a view directly from a temporary `Value`, or indexing a temporary `Config`, is
rejected. Converter results should own their data; do not retain these views.

### Creating a modified config

`config.with_values(additions, destination_schema)` returns a new validated `Config`.
The additions may be a `TableValue` or named entries using the same conversions as
`make_table`:

```cpp
auto config = frame_config.with_values(
    {{"kind", "three_atom"}}, MoleculeFrameSettings::schema());
```

Matching top-level keys are replaced; other values are retained. Nested tables and
arrays are replaced as whole values, rather than merged recursively. The complete
result is validated against the explicit destination schema, including defaults,
constraints, tagged-schema selection, and validators. Invalid results throw `Error`.
The original config and additions remain unchanged. Empty additions still validate
against the destination schema. Existing values, including defaults from the source
config, remain present and must be accepted by that schema.

Consuming a configuration with `std::move(config).values()` transfers its owned
`TableValue`. Calling `values()` on a live lvalue borrows the table instead.

## Constructing values

For a complete program using all three builders with application types, see
[Build values from application objects](../examples/value-builders.md).

`to_value` converts ordinary C++ values into `Value`. `make_table` creates a
`TableValue` from named entries, and `make_table_value` creates a table already
wrapped in a `Value` for nesting. Existing containers are converted with `to_value`:

```cpp
const auto table = make_table({
    {"kind", "constant"},
    {"value", 1.0},
    {"shape", std::array{3, 3}},
    {"output", make_table_value({{"file", "trajectory.xyz"}})}});
const auto samples = to_value(std::vector<double>{1.0, 2.0});
const double buffer[]{1.0, 2.0, 3.0, 4.0};
const auto slice = to_value(std::span{buffer}.subspan(1, 2));
const auto from_pointer = to_value(std::span{buffer + 1, std::size_t{2}});
```

Use `make_array(size, getter)` to read elements through an index:

```cpp
const auto squares = make_array(4, [](std::size_t index) {
    return index * index;
});
// Produces [0, 1, 4, 9].
```

The getter receives a `std::size_t` index, once per element from zero to
`size - 1`, in order. Each result is converted with `to_value`, so it may be a
scalar, table, nested container, or serializable object. Values are built directly
without an intermediate buffer. Stateful and move-only callables are invoked as
lvalues without copying them. A zero size produces an empty array without calling
the getter. Exceptions from the getter or conversion propagate to the caller.

`to_value(value)` calls `converter<T>::write(value)`. The default implementations
live in `default_value_converters.hpp`; applications can specialize `converter<T>`
or pass a local converter to `to_value(value, conversion)`. See
[custom converters and containers](converters.md#custom-converters-and-containers) for adapters
that use these builders to write application-owned storage.

Conversion accepts `Value`, `Scalar`, `TableValue`, `Config`, scalar C++ values,
and types with an external `converter<T>`. Objects providing `Config to_config() const`
are supported by the default converter. Conversion recurses through:

- `std::vector<T>`, `std::array<T, N>`, and `std::span<T, Extent>`;
- `std::map<std::string, T>` and `std::unordered_map<std::string, T>`.

These containers can be mixed and nested. Each element uses its default converter;
no container loop is needed in the caller. A domain object's `to_config()` can
supply its mapping, validation, and defaults through the default converter.
Spans support mutable or const elements and fixed or dynamic extents. Conversion
copies their elements into owned values; the result does not retain the span.
Converting a `Config` copies its normalized values. Empty arrays remain arrays,
and empty maps remain tables. Map iteration order is not retained.

### Serializing tensors

The [tensor field example](../examples/tensor-fields.md) shows complete reading
and writing converters for an application matrix and coordinate vectors.

`make_tensor(buffer_span, shape)` copies a contiguous row-major buffer into nested
array values. Supply `make_tensor(buffer_span, shape, strides)` for other layouts:

```cpp
const double buffer[]{1, 2, 3, 0, 4, 5, 6, 0}; // Padded rows
const auto matrix = make_tensor(
    std::span{buffer},
    std::array<std::size_t, 2>{2, 3},
    std::array<std::size_t, 2>{4, 1});
// Produces [[1, 2, 3], [4, 5, 6]].
const auto table = make_table({{"matrix", matrix}});
```

Shape and strides are `std::array<std::size_t, Rank>`, with positive rank.
Strides are measured in elements, not bytes. Nonnegative strides support padded,
column-major, transposed, and subsampled layouts; zero strides repeat elements.
Negative strides are not supported. Use `buffer_span.subspan(offset)` to select a
starting offset. The helpers check element-count and offset overflow and ensure
all accessed elements lie inside the span. Extra buffer elements are ignored.

For sources accessed through logical indices, use `make_tensor(shape, getter)`.
For example, separate row allocations do not need to form a contiguous buffer:

```cpp
const std::vector<std::vector<double>> rows{{1, 2, 3}, {4, 5, 6}};
const auto matrix = make_tensor(
    std::array<std::size_t, 2>{2, 3},
    [&](const std::array<std::size_t, 2>& indices) {
        return rows[indices[0]][indices[1]];
    });
// Produces [[1, 2, 3], [4, 5, 6]].
```

The getter receives `const std::array<std::size_t, Rank>&` and returns the scalar
at those indices. It is called once per element in row-major order (last index
varies fastest), and each result is converted with `to_value`. Nested values are
built directly without an intermediate flat buffer or assumptions about storage,
strides, or padding. Stateful and move-only callables are invoked as lvalues
without copying them. The getter must not retain the indices reference.
Zero-sized dimensions produce the same empty arrays as the span overloads and
never invoke the getter. Element-count overflow is checked before invoking it;
exceptions from the getter or scalar conversion propagate to the caller.

`to_value(tensor)` and `make_table({{"matrix", tensor}})` also accept the library's
own `Tensor<T, Rank>`, including inside containers. Its stored element count must
match its shape. All conversions produce owned nested values without retaining
buffer pointers or layout metadata.

Zero extents produce empty arrays without reading the buffer. Nested arrays
cannot preserve dimensions after an empty dimension: shape `{0, 3}` becomes `[]`
and reads back with shape `{0, 0}`.

## Compile-time helpers

The scalar-kind helpers `raw_single_to_kind`, `single_kind_to_str`, `is_same_kind`,
and `is_numeric_kind` support constant evaluation, as do `Extent` construction
and tensor element-count and stride calculations. `Tensor` construction, accessors,
and indexing can also be used inside a constant expression:

```cpp
static_assert([] {
    const Tensor<int, 2> tensor({2, 2}, {1, 2, 3, 4});
    return tensor(1, 0) == 3;
}());
```

Under C++20, the tensor's vector allocation must be released within the same
constant evaluation, as in this example. Bounds errors and arithmetic overflow
still throw at runtime; evaluating those error paths in a constant expression
fails compilation. Schema construction and config validation remain runtime operations.
