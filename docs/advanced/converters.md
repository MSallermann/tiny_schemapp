# Conversion and custom containers

For complete programs, start with the worked examples on
[custom types](../examples/custom-types.md),
[custom containers](../examples/custom-containers.md), and
[`converter<T>` specializations](../examples/default-converters.md).
The [configuration wrapper example](../examples/configuration-wrappers.md) gives
an existing type its own configuration interface and supplies path context
through a local converter.
This chapter covers the underlying contracts and other composition patterns.

For options that vary per load or save, see [conversion context](conversion-context.md).
Callbacks can accept a trailing `const ReadContext&` or `const WriteContext&`;
this works with local converters, default specializations, and domain methods.

## Custom converters and containers

Converters connect the schema's values to application types. A destination can
be a domain object, a container with its own storage API, or a third-party matrix.
The converter chooses how to construct and populate it. `Field` and `Schema`
describe the serialized representation independently of that choice.

| Need | Extension |
| --- | --- |
| Map a record's named fields | `bind<T>()`, which is itself a converter. |
| Define a local representation or capture construction parameters | `make_converter<T>(read, write)` or a converter object passed explicitly. |
| Use the same representation by default wherever `T` appears | A specialization of `tiny_schema::converter<T>`, defined before first use. |
| Reuse an existing record binding as the default converter | A specialization that [inherits from or delegates to the binding](#making-a-binding-the-default-converter). |
| Give an existing type an application-owned configuration interface | A [wrapper](domain-types.md#configuration-wrappers) with `schema()`, `from_config()`, and `to_config()`. |

`make_converter<T>()` only constructs a converter object. It does not register
anything globally or change `converter<T>`. Store that object and pass it at the
call sites that should use it. A default specialization is a compile-time C++
customization, normally placed in a header included before conversion of `T`.
Its operations must be usable on a default-constructed `converter<T>{}`.

The same converter serves `Config::get<T>()`, `ValueView::as<T>()`,
`to_value(value, conversion)`, and binding mappings with `.convert_with(conversion)`.
An external converter keeps the application type independent of tiny_schema.
It may construct a non-default-constructible or move-only result.

### External and local converters

A bidirectional converter provides two const operations: `read(ValueView) -> T` and
`write(const T&) -> Value`. Return types must match exactly. You can check both
signatures with `ValueConverterFor<Conversion, T>`; the concept does not check
schema compatibility or round-trip behavior. Reads only require `read()` and
writes only require `write()`.

Here is a complete application-owned container and its default converter.
The container exposes insertion and indexed access; the converter supplies the
array representation. Include `<cstddef>` and `<stdexcept>`:

```cpp
class AtomList
{
   public:
    void append(int atom)
    {
        if (count_ == 4) throw std::length_error("At most four atoms fit");
        atoms_[count_++] = atom;
    }
    std::size_t size() const { return count_; }
    int at(std::size_t index) const
    {
        if (index >= count_) throw std::out_of_range("Atom index");
        return atoms_[index];
    }

   private:
    int atoms_[4]{};
    std::size_t count_ = 0;
};

template <>
struct tiny_schema::converter<AtomList>
{
    AtomList read(tiny_schema::ValueView view) const
    {
        AtomList atoms;
        for (auto item : view.as_array()) atoms.append(item.as<int>());
        return atoms;
    }

    tiny_schema::Value write(const AtomList& atoms) const
    {
        return tiny_schema::make_array(atoms.size(),
            [&](std::size_t i) { return atoms.at(i); });
    }
};

static_assert(ValueConverterFor<tiny_schema::converter<AtomList>, AtomList>);
```

Declare the specialization in a shared header before first use. It supplies
`config.get<AtomList>("atoms")`, `view.as<AtomList>()`, `to_value(atoms)`,
`make_table({{"atoms", atoms}})`, and ordinary binding fields:

```cpp
struct Frame { AtomList atoms; };
auto frame = bind<Frame>().field(
    Field::Int("atoms").min(0).array().max_elements(4), &Frame::atoms);

auto loaded = tiny_schema::toml::load("frame.toml", frame);
Config saved = frame.to_config(loaded);
AtomList atoms = saved.get<AtomList>("atoms");
Frame restored = frame.from_config(saved);
```

The matching `frame.toml` is:

```toml
atoms = [1, 4, 7]
```

The schema checks nonnegative IDs and the array length before constructing the
container. `append()` also enforces capacity when the converter is used directly
on a raw value. A custom type does not need iterators, `push_back()`, schema
methods, or inheritance; its converter can use whichever operations it exposes.
Built-in containers of this type, such as `std::vector<AtomList>`, automatically
use the specialization for each element.

Use a local converter when one type needs another representation. A converter
object can be written directly, or assembled with `make_converter<T>(read, write)`:

```cpp
struct Point { double x, y; };
auto point = make_converter<Point>(
    [](ValueView view) {
        auto table = view.as_table();
        return Point{table["x"].as<double>(), table["y"].as<double>()};
    },
    [](const Point& p) { return make_table_value({{"x", p.x}, {"y", p.y}}); });

Point p = config.get<Point>("position", point);
Value saved = to_value(p, point);

struct Particle { Point position; };
auto particle = bind<Particle>().field(
    Field::Table("position", {Field::Float("x"), Field::Float("y")}),
    member(&Particle::position).convert_with(point));
```

Use `.field(field, property(getter, setter).convert_with(conversion))` for properties.
Local converters are owned by the binding and must be copyable. A local converter
for the complete destination type takes precedence; otherwise it is applied
recursively to the elements of vectors, fixed arrays, and string-keyed maps. The same rule applies
to `get<T>`, `as<T>`, and `to_value(value, conversion)`.

A record binding implements this contract for its value type; a tagged binding
implements it for its complete storage type, such as `std::variant<A, B>`,
`std::any`, or `std::unique_ptr<Base>`. Pass either wherever a converter is
accepted, including nested containers. Tagged writes reject null pointers. No
separate child-binding conversion mechanism exists. Defaults for
containers also use each element's default converter. Tensor defaults support
scalar elements; use a converter for the whole application tensor for other
representations.

Converters do not infer schemas. `Config` applies its explicit schema before
extraction, and bindings validate their own schema on both conversion directions.
Reading directly from a raw `ValueView` performs conversion checks only.

`make_converter` stores its callbacks by value, and both must be callable through
a const reference. Callbacks can capture construction parameters, an element
binding, or application services. Captured references must outlive the converter
and any binding that copies it. `get<T>()`, `as<T>()`, and `to_value()` borrow an
explicit converter for the call and also accept noncopyable converter objects.
Binding mappings own their policies, so those policies must be copyable.

Readers borrow the input view and should return owning application values.
Use the view's checked accessors to preserve locations in conversion errors;
`ValueView::as<T>()` wraps other reader failures with the current path. A converter
receives one selected value. For a member that depends on sibling fields, use
[config-aware member loading](member-loading.md#config-aware-member-loading).

The public `schema.hpp` header includes these implementation headers:

| Header | Contents |
| --- | --- |
| [`impl/value_converters.hpp`](../../include/tiny_schema++/impl/value_converters.hpp) | The `converter<T>` contract, callback and deferred adapters, and both `to_value()` overloads. |
| [`impl/value_builders.hpp`](../../include/tiny_schema++/impl/value_builders.hpp) | `make_table()`, `make_table_value()`, `make_array()`, and `make_tensor()`. |
| [`impl/default_value_converters.hpp`](../../include/tiny_schema++/impl/default_value_converters.hpp) | Built-in converter implementations and container composition. |

### Composing custom containers with element converters

There are two independent choices: how to construct the container and how to
convert each element. The supplied vector, fixed-array, and map converters handle
their traversal automatically. For another container, write that traversal and
delegate elements with `item.as<Element>(conversion)` and
`to_value(element, conversion)`.

This application helper works for default-constructible containers exposing
`value_type`, `push_back`, and iteration, including `std::deque` and `std::list`.
It owns copies of the element policy. Other container APIs can use the same
pattern with their own insertion and traversal methods:

```cpp
template <class Container, class ElementConversion>
auto sequence_converter(ElementConversion conversion)
{
    using Element = typename Container::value_type;
    return make_converter<Container>(
        [conversion](ValueView view) {
            Container result;
            for (auto item : view.as_array())
                result.push_back(item.template as<Element>(conversion));
            return result;
        },
        [conversion](const Container& values) {
            ArrayValue result;
            for (const auto& value : values)
                result.push_back(to_value(value, conversion));
            return Value{std::move(result)};
        });
}
```

Use the `Point` type and local `point` converter from above. Include `<deque>`:

```cpp
using Points = std::deque<Point>;
auto points = sequence_converter<Points>(point);

struct Track { Points points; };
auto track = bind<Track>().field(
    Field::Table("points", {Field::Float("x"), Field::Float("y")}).array(),
    member(&Track::points).convert_with(points));

auto loaded = tiny_schema::toml::load("track.toml", track);
Config saved = track.to_config(loaded);
Points restored = saved.get<Points>("points", points);
```

The matching `track.toml` is:

```toml
[[points]]
x = 1.0
y = 2.0

[[points]]
x = 3.0
y = 4.0
```

`points` converts the complete deque; its callbacks use `point` for each element.
The helper also accepts a record binding or another container converter as its
element policy. Empty sequences need no special case. Element reads use borrowed
views, preserving array-index paths in diagnostics, and `push_back` can accept
move-only results.

The resulting converter composes inside the supplied containers too:

```cpp
using Groups = std::map<std::string, Points>;
Groups groups{{"first", loaded.points}};
Value encoded = to_value(groups, points);
Groups restored_groups = ValueView(encoded).as<Groups>(points);
```

A generic `converter<Container<T>>` specialization can alternatively provide
`read(ValueView, const ElementConversion&) -> Container<T>` and
`write(const Container<T>&, const ElementConversion&) -> Value`. These overloads
let `get<Container<T>>(name, element_conversion)` and `.convert_with(element_conversion)`
pass the element policy into the specialization. Supply one-argument operations
as well, or default the policy argument, for the default-converter path. Constrain
each operation to the element conversions it supports. A converter for the complete
container takes precedence over this element-policy route.

### Constructing application objects

A local converter can construct objects that the application does not own or cannot
modify. Its reader receives the selected value; table readers can obtain an owning
child `Config` with `view.as<Config>()`:

```cpp
auto coordinates = make_converter<std::unique_ptr<Coordinate>>(
    [](ValueView view) {
        const auto child = view.as<Config>();
        return std::make_unique<Coordinate>(child.get<int>("i"), child.get<int>("j"));
    },
    [](const std::unique_ptr<Coordinate>& coordinate) {
        return make_table_value({{"i", coordinate->i()}, {"j", coordinate->j()}});
    });

auto coordinate = config.get<std::unique_ptr<Coordinate>>("coordinate", coordinates);
auto list = config.get<std::vector<std::unique_ptr<Coordinate>>>("coordinates", coordinates);
auto named = config.get<std::map<std::string, std::unique_ptr<Coordinate>>>(
    "named_coordinates", coordinates);
```

The same element converter composes through arrays and maps. Results may be
move-only. Arrays preserve order; maps preserve keys. Empty collections do not
invoke the element converter. Conversion failures retain the field, array-index,
or map-key context in `format_error()`.

The [tensor field example](../examples/tensor-fields.md) loads a column-major
application matrix and a `std::vector<Vec3>` from nested numeric arrays. It shows
both a converter for a whole matrix and an element converter applied to each row.
Tensor fields validate the serialized shape independently of the destination type.

For dynamic application matrices, a reader can also use
`view.as<Tensor<double, 2>>()` and construct the result from its shape and row-major
data. The tensor converter checks rank, rectangularity, scalar kind, and
destination range.

### Validation during conversion

Declare child constraints in the parent schema to check them when constructing
`Config`. Reading a child with `get<Config>()` preserves normalized values without
rerunning validators. The default converter for types with `T::from_config()`
does not implicitly apply `T::schema()`.

Bindings validate their declared schema when reading and writing. A custom
converter can apply another schema explicitly inside its reader:

```cpp
auto particles = make_converter<Particle>(
    [schema](ValueView view) {
        const auto child = view.as<Config>();
        const Config checked(child.values(), schema, std::string{view.path()});
        return Particle::from_config(checked);
    },
    [](const Particle& particle) { return to_value(particle.to_config()); });
auto particle = config.get<Particle>("particle", particles);
```

Validation runs before construction and leaves the source values unchanged.
Passing the view's path preserves the full child location in validation errors.

### Making a binding the default converter

A `RecordBinding<T>` already provides `read(ValueView) -> T` and
`write(const T&) -> Value`. Reuse those operations in a `converter<T>`
specialization to make an existing binding the default for its application type.
The application type itself needs no library-specific methods.

Expose the binding through a factory and inherit its conversion operations. This
example can live in a shared header:

```cpp
#pragma once
#include <tiny_schema++/schema.hpp>
#include <string>

struct MyConfig
{
    double value;
    std::string name;
};

inline tiny_schema::RecordBinding<MyConfig> make_my_config_binding()
{
    using namespace tiny_schema;
    return bind<MyConfig>()
        .field(Field::Float("value"), &MyConfig::value)
        .field(Field::String("name"), &MyConfig::name);
}

template <>
struct tiny_schema::converter<MyConfig> : tiny_schema::RecordBinding<MyConfig>
{
    converter() : RecordBinding<MyConfig>(make_my_config_binding()) {}
};


```

The factory is defined before the specialization's constructor calls it. This
factory only binds scalar members and does not use default conversion of
`MyConfig`, so no forward declaration is needed. Include the header before the
first use that would instantiate `converter<MyConfig>` in every translation unit.
No runtime registration occurs. [Example 11](../examples/default-converters.md)
also explains when a forward declaration can help with ordering.

Default conversion now works for individual records, ordinary binding members,
and supported containers of records. For example, include
`<tiny_schema++/toml.hpp>` and `<vector>` to read this `settings.toml`:

```toml
[config]
value = 1.5
name = "primary"

[[configs]]
value = 2.0
name = "secondary"
```

```cpp
const auto binding = make_my_config_binding();
const Schema schema{
    Field::Table("config", binding.schema()),
    Field::Table("configs", binding.schema()).array()};
const Config input(tiny_schema::toml::from_file("settings.toml"), schema);

auto config = input.get<MyConfig>("config");
auto configs = input.get<std::vector<MyConfig>>("configs");
Value saved = to_value(config);
Value saved_configs = to_value(configs);
```

The inherited operations retain the binding's validation and construction
behavior. Parent field schemas still need explicit declarations. This also does
not provide `MyConfig::schema()`, which the one-argument
`toml::load<MyConfig>(filename)` requires. Use `toml::load(filename, binding)`
or the explicit-schema overload instead.

The inheritance form calls the factory whenever a default converter is
constructed. To reuse one binding without rebuilding or copying it on each
conversion, replace the specialization above with this forwarding wrapper:

```cpp
template <>
struct tiny_schema::converter<MyConfig>
{
    MyConfig read(tiny_schema::ValueView view) const
    {
        return binding().read(view);
    }

    tiny_schema::Value write(const MyConfig& value) const
    {
        return binding().write(value);
    }

   private:
    static const tiny_schema::RecordBinding<MyConfig>& binding()
    {
        static const auto instance = make_my_config_binding();
        return instance;
    }
};
```

Keep the factory visible before this specialization, as in the first example.
The shared binding is initialized on first use and
also shares its callback state. Captured references must outlive it; callbacks
that mutate shared state need appropriate synchronization for concurrent use.
Keep passing a local binding explicitly when its dependencies vary by call or
belong to a shorter application scope.
