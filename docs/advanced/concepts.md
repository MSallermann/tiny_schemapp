# Core concepts

## How the pieces fit together

A **schema** describes serialized fields: their names, shapes, defaults, and
constraints. A **Config** owns values normalized against that schema. A
**converter** reads one value into a C++ type and writes that type back to a value.
A **binding** combines a schema with the conversion of a record or tagged object.

Choose the entry point that matches your application:

| Task | Entry point |
| --- | --- |
| Load and save an ordinary settings struct | `bind<T>()` and `toml::load(filename, binding)` |
| Work directly with validated configuration values | `Config(raw, schema)` and `config.get<T>(name)` |
| Support a custom type or container | A local converter or `converter<T>` specialization |
| Customize one member using sibling input fields | A mapping's `.load_from(reader)` |

A converter chooses a C++ representation; it does not infer a field schema.
The same schema can support different application types, and the same C++ type
can have several local converters.

## Loading and saving a record

Loading through a record binding proceeds in this order:

1. Validate input, apply defaults, and run schema and binding validators.
2. Create the starting object with `T{}` or `.initialize(factory)`.
3. Load and assign mapped fields in their registration order.

An ordinary mapping reads its named field; an absent optional field keeps the
object's initial value. A `.load_from()` mapping reads the complete normalized
table and runs even when its own optional field is absent. It sees input values,
including sibling defaults, regardless of earlier assignments to the C++ object.

`.construct(factory)` replaces steps 2 and 3. The factory builds the complete
object, which supports immutable types. `.initialize()` and `.construct()` are
mutually exclusive. See [custom construction](bindings.md#custom-construction)
for the exact requirements and examples.

Saving invokes the mapped getters, converts their results, and validates the
output. Saving does not call initialization, construction, or member-loading
callbacks. Schema-only fields have no getter and do not supply output values.

## Local and default conversion

`make_converter<T>(read, write)` creates an object. Pass it explicitly to
`.convert_with()`, `get<T>()`, `as<T>()`, or `to_value()`. It has no global effect.

Specializing `tiny_schema::converter<T>` supplies default conversion at compile
time. Define the specialization before its first use, normally in a shared
header. There is no runtime converter registry. See
[conversion and custom containers](converters.md) for both forms.

## Headers and value model

| Header | Contents |
| --- | --- |
| `<tiny_schema++/schema.hpp>` | Format-independent values, schemas, validation, and typed access; standard library only. |
| `<tiny_schema++/toml.hpp>` | Schema layer plus TOML conversion, loading, and writing; requires toml++. |
| `<tiny_schema++/tiny_schema.hpp>` | Both layers. |

### Namespace boundaries

| Namespace | Purpose |
| --- | --- |
| `tiny_schema` | Public schemas, values, views, configurations, bindings, converters, and value builders. |
| `tiny_schema::toml` | Public TOML table conversion, file loading, formatting, and writing. |
| `tiny_schema::detail` | Internal schema checks, normalization, diagnostics, and converter detection. |
| `tiny_schema::toml::detail` | Internal TOML node traversal. |

Application code uses the first two namespaces. Customize conversion by specializing
`tiny_schema::converter<T>` or passing a converter created with
`tiny_schema::make_converter<T>`; neither requires using `detail`.
See [custom converters and containers](converters.md#custom-converters-and-containers) for
complete adapters and their use in bindings.

The `impl/` headers split implementation by responsibility. Public declarations live
there too, so a header's location does not determine API visibility: its namespace
does. Include one of the public headers above. Names under `detail` are implementation
helpers and are not application extension points.

Parsers produce a `TableValue`. Constructing `Config(raw, schema, path)` validates
that table and applies defaults without modifying the input. The optional `path`
argument, often a filename, prefixes validation diagnostics.

The format-independent representation consists of:

- `Scalar`: `std::variant<double, std::int64_t, bool, std::string>`.
- `Value`: null, a scalar, an array, or a table.
- `ArrayValue`: `std::vector<Value>`.
- `TableValue`: `std::unordered_map<std::string, Value>`.

Use `value.holds<Null>()`, `value.holds<Scalar>()`, `value.holds<ArrayValue>()`, or
`value.holds<TableValue>()` to inspect a value, and `value.get<T>()` to access the
matching representation. Prefer the [typed accessors](values.md#reading-validated-values)
when reading configuration fields.

`value.visit(visitor)` passes a const reference to the active logical category:
`Scalar`, `Null`, `ArrayValue`, or `TableValue`. The visitor must handle all four
with the same return type and reference category. Container ownership pointers
are implementation details and cannot be requested through `get<T>()` or
`holds<T>()`. Const values, including those borrowed from a `Config` or
`ValueView`, expose read-only container contents through both getters and visitors.

Nested values have owning, deep-copy semantics. Copying a `Value`, `TableValue`,
or `Config` produces an independent value tree. Array order is preserved; table
and map key order is not.

For checked insertion into a raw `Value`, use `append()` for arrays and
`insert_or_assign()` for tables. These methods check the destination category and
reject moves that would make a value own itself. They do not apply a schema.

```cpp
Value items{ArrayValue{}};
items.append(to_value(3));

Value record{TableValue{}};
record.insert_or_assign("items", std::move(items)); // items now holds Null.
record.insert_or_assign("snapshot", record);      // An independent copy before insertion.
```

Passing an lvalue copies its complete tree before insertion, so copying an owner
into a child is safe. Passing an rvalue transfers its storage; moving a value into
itself or one of its descendants throws `Error` before changing either value.
Wrong destination categories also throw `Error` before consuming the source.
Allocation failures may consume a moved source. Normal container invalidation
rules still apply to borrowed references and views.

Mutable `get<ArrayValue>()` and `get<TableValue>()` remain available for direct
container access. **Raw edits must preserve acyclic ownership:** do not move a
`Value` or its backing container into its own subtree, including through
insertion or swaps. For example, `items.get<ArrayValue>().push_back(std::move(items))`
violates this precondition and can leak an owning cycle. Standard container
operations bypass the checks in the insertion helpers; the library does not make
that raw expression safe.
