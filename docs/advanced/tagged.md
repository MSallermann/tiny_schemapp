# Tagged configurations and polymorphism

The [tagged storage example](../examples/type-erasure.md) loads the same TOML list
into `AnyTransform`, `std::any`, and `std::variant` storage and saves it again.
This chapter also covers tagged schemas without a class hierarchy.

## Tagged tables

`Schema::Tagged` selects a schema for the current table using a string discriminator:

```cpp
const auto frame_schema = Schema::Tagged("kind", {
    {"none", Schema{}},
    {"three_atom", Schema{
        Field::Int("i").min(0),
        Field::Int("j").min(0),
        Field::Int("k").min(0)}}});
const Config frame(tiny_schema::toml::from_file("frame.toml"), frame_schema);
const auto kind = frame.get<std::string>("kind");
```

```toml
kind = "three_atom"
i = 0
j = 1
k = 2
```

No containing table is needed. A domain object's `schema()` can return this schema
and its `to_config()` can serialize the discriminator and payload at the root.
The same schema can be reused in `Field::Table`, arrays of tables, and `Field::Map`.

A tag can select different input forms that all construct the same C++ type.
The [configuration wrapper example](../examples/configuration-wrappers.md) uses
`source = "inline"` and `source = "file"` to produce a `MoleculeType` through
an existing binding.

`Field::Tagged(name, discriminator, alternatives)` is a convenience wrapper for
`Field::Table(name, Schema::Tagged(discriminator, alternatives))`:


```cpp
const Schema schema{
    Field::Tagged("surface", "kind",
        std::unordered_map<std::string, Schema>{
            {"none", Schema{}},
            {"constant", Schema{Field::Float("value").default_value(1.0)}},
            {"polynomial", Schema{Field::Float("coefficients").array()}}})};
```

```toml
[surface]
kind = "constant"
# value defaults to 1.0 for this alternative.
```

Alternative schemas describe payload fields and must not redeclare `kind`.
The library adds and validates the discriminator field in each alternative,
then applies that alternative's defaults. Input must contain a supported string
tag so the alternative can be selected. Unknown tags and invalid payloads fail
validation. Read the resulting table with `config.get<Config>("surface")`.

Alternatives must be ordinary field-based schemas; they may contain tagged fields.
Put fields and extra-entry rules in the alternatives, rather than on the tagged
schema itself. Each alternative retains its defaults, constraints, and validators.
Validators added to the tagged schema run after the selected alternative's validators
and receive the complete normalized table, including the discriminator. All
alternative definitions are checked even when an alternative is not selected.

Add variants to an existing tagged schema with the chainable `add_case` method:

```cpp
auto schema = Schema::Tagged("kind", {
    {"three_atom", ThreeAtomFrame::schema()},
    {"water_frame", WaterFrame::schema()}});
schema.add_case("sum", Sum::schema());
```

`add_case(tag, payload_schema)` mutates the schema and returns `Schema&`. It uses
the same payload rules as `Schema::Tagged`, preserving defaults, constraints,
extra-entry rules, and validators. Duplicate or empty tags, a non-tagged receiver,
and payloads that redeclare the discriminator or are themselves tagged throw
`Error` without inserting a case. Payload definition checks still occur during
`schema.validate()` or config construction. Register cases before copying or
embedding the schema; registration does not update earlier copies.

## Tagged bindings and storage

`tagged<ValueType>("kind")` returns the complete `ValueType` named in the template
argument. The binding selects a payload schema by tag on input. A storage adapter
wraps the constructed payload and provides checked access on output.

| Storage | Example | Requirements |
| --- | --- | --- |
| `std::variant<A, B>` | `tagged<std::variant<A, B>>("kind")` | Each case type is an exact, unique alternative; move-only alternatives work. |
| `std::any` | `tagged<std::any>("kind")` | Payloads must be copy constructible; matching uses the exact stored type. |
| `std::unique_ptr<Base>` | `tagged<std::unique_ptr<Base>>("kind")` | Publicly derived payloads, a virtual base destructor, and RTTI for checked access. |
| Application wrapper | `tagged<AnyMove>("kind", storage)` | A copyable adapter implementing the operations below. |

Concrete payload types do not need a `kind()` method. The binding owns the mapping
between types and serialized tags. `read()` and `from_config()` return `ValueType`;
`write()` and `to_config()` both take `const ValueType&`. For pointer storage,
pass the pointer itself to `to_config()`, without dereferencing it.

The converter's `write()` requires the declared storage type exactly. Wrap a
concrete payload in that storage before passing it to `write()` or `to_value()`.
This lets an element binding compose through containers even when its storage,
such as `std::any`, could implicitly hold the entire container.

For example, these payloads share no base class:

```cpp
struct Translation { double distance; };
struct Rotation { double angle; };
using Move = std::variant<Translation, Rotation>;

auto translation = bind<Translation>()
    .field(Field::Float("distance").greater_than(0.0), &Translation::distance);
auto rotation = bind<Rotation>()
    .field(Field::Float("angle").greater_than(0.0).max(180.0), &Rotation::angle);
auto moves = tagged<Move>("kind")
    .add_case("translate", translation)
    .add_case("rotate", rotation);

Move move = tiny_schema::toml::load("move.toml", moves);
tiny_schema::toml::write_file(move, "saved.toml", moves);
```

The corresponding `move.toml` is:

```toml
kind = "translate"
distance = 0.1
```

Changing the tag to `"rotate"` selects the other payload, which requires an
`angle` instead. A containing record can use
`member(&Settings::moves).convert_with(moves)` for a `std::vector<Move>`;
standard container composition applies to the complete storage type.

The [pointer-storage example](../examples/tagged-configurations.md) is a complete
program using a class hierarchy. The
[storage comparison](../examples/type-erasure.md) implements a custom wrapper
whose concrete payloads are unrelated, then uses the same bindings and TOML
with `std::any` and `std::variant`.

## Custom storage adapters

See **[a complete custom storage implementation](../examples/type-erasure.md#use-an-application-wrapper)**:
`AnyTransform` owns its concrete object through an internal `Model<T>`, exposes
an application operation, and implements checked `target<T>()` access.
`TransformStorage` adapts that actual wrapper to the binding. The example includes
all class definitions, a runnable program, input TOML, and expected output.

For every registered payload type `T`, the adapter provides:

```cpp
// Signatures on an application-defined adapter:
template <class T>
AnyMove wrap(T value) const;

template <class T>
const T* get_if(const AnyMove& value) const;
```

`wrap<T>()` takes ownership of the constructed value. `get_if<T>()` returns null
when the value is another type, otherwise a pointer to its contained `T`. That
pointer must remain valid while the input value is alive and unchanged. Access
must not mutate the value or adapter. A wrapper exposing only behavioral methods
needs to add checked target access or supply an equivalent adapter; the library
cannot reconstruct a hidden concrete payload from behavior alone.

Pass the adapter explicitly with `tagged<AnyMove>("kind", storage)`. It need not
be default constructible, and it may capture application dependencies. The binding
owns a copy; copied bindings copy their adapters. Captured references must outlive
their use. The resulting wrapper may be move-only and need not have a default
constructor. As with other member mappings, the containing object must provide a
valid initial member or use custom construction when a field cannot be default
constructed or assigned.

Alternatively specialize `tiny_schema::tagged_storage<AnyMove>` before first use
to make the adapter the default for `tagged<AnyMove>("kind")`. This customization
controls storage only. It does not register schemas, cases, or `converter<AnyMove>`.
A tagged binding still supplies the actual read/write converter.

Compile-time checks at `add_case()` report unsupported wrapping or access
operations. The supplied `std::any` adapter rejects move-only payloads; a
move-capable wrapper or variant can store them instead.

## Case selection and validation

On input, validation selects the tag and checks the chosen payload before any
construction or wrapping. The binding removes the discriminator from the
normalized payload before passing it to its record binding. Payload construction
policies, including `.initialize()` and `.construct()`, still apply.

On output, the binding asks each registered case for checked access and requires
exactly one match. It then reads that case's getters, inserts its registered tag,
and validates the result. Matching completes before any getters or validators
run. Payload validators run before the tagged binding's validators, once per
conversion at this boundary, just as on input.

No match is an error: examples include an empty `std::any`, a null pointer, an
unregistered stored type, or a variant with no active registered alternative.
Multiple matches are also errors. Registering one concrete type under two tags
loses the information needed to distinguish those tags when saving. With pointer
storage, registering both a base and a derived payload may match both. Use
distinct payload types or an adapter with mutually exclusive matching; registration
order never selects a winner.

The old `tagged<Base>()` spelling is replaced by
`tagged<std::unique_ptr<Base>>()`. A base `kind()` method, if present for application
purposes, no longer participates in serialization. Only the pointer adapter
requires inheritance and RTTI; other storage policies have their own requirements.
