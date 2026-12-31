# 16. Choose storage for tagged configurations

Load the same transformation pipeline into three different C++ storage types.
Start with [`std::variant`](#start-with-a-variant), then compare
[`std::any`](#store-values-in-stdany) and an
[`AnyTransform` wrapper](#use-an-application-wrapper).

Each version is a separate program. Save the shared `transforms.hpp` below,
choose one `main.cpp`, and build with the [usual setup](../getting-started.md).
The wrapper version also needs the supplied `any_transform.hpp`.

## Shared input and types

All three programs use this `input.toml`:

```toml
[[transforms]]
kind = "shift"
distance = 2.0

[[transforms]]
kind = "scale"
factor = 3.0
```

Starting from `1.0`, the pipeline adds `2.0`, then multiplies by `3.0`. The
result is `9.0`.

Save these concrete types and their bindings as `transforms.hpp` beside
`main.cpp`. `Shift` and `Scale` share no base class. Each binding describes only
its payload; the tagged binding in each program handles `kind`.

```cpp
#pragma once
#include <tiny_schema++/tiny_schema.hpp>

struct Shift
{
    double distance;
    double apply(double x) const { return x + distance; }
};

struct Scale
{
    double factor;
    double apply(double x) const { return x * factor; }
};

inline tiny_schema::RecordBinding<Shift> shift_binding()
{
    using namespace tiny_schema;
    return bind<Shift>().field(Field::Float("distance"), &Shift::distance);
}

inline tiny_schema::RecordBinding<Scale> scale_binding()
{
    using namespace tiny_schema;
    return bind<Scale>()
        .field(Field::Float("factor").greater_than(0.0), &Scale::factor);
}
```

## Start with a variant

`std::variant<Shift, Scale>` lists the possible types at compile time. The tagged
binding loads the selected alternative; `std::visit` calls its `apply()` method.

Use this complete `main.cpp`:

```cpp
#include "transforms.hpp"
#include <iostream>
#include <variant>
#include <vector>

using Transform = std::variant<Shift, Scale>;

struct Settings
{
    std::vector<Transform> transforms;
};

double evaluate(const Settings& settings)
{
    double result = 1.0;
    for (const auto& transform : settings.transforms)
        result = std::visit(
            [result](const auto& value) { return value.apply(result); }, transform);
    return result;
}

int main()
{
    using namespace tiny_schema;

    auto transforms = tagged<Transform>("kind")
        .add_case("shift", shift_binding())
        .add_case("scale", scale_binding());

    auto binding = bind<Settings>()
        .field(Field::Table("transforms", transforms.schema()).array(),
               member(&Settings::transforms).convert_with(transforms));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << "Result: " << evaluate(settings) << '\n';
        tiny_schema::toml::write_file(settings, "effective.toml", binding);

        auto restored = tiny_schema::toml::load("effective.toml", binding);
        std::cout << "Reloaded: " << evaluate(restored) << '\n';
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

The library supplies the variant storage adapter. Each registered concrete type
must appear exactly once in the variant. Move-only alternatives are supported.

### Result

This version and the two below print:

```text
Result: 9
Reloaded: 9
```

All three write the same `effective.toml`, preserving the order, tags, and payloads:

```toml
[[transforms]]
kind = "shift"
distance = 2.0

[[transforms]]
kind = "scale"
factor = 3.0
```

Files saved by one version can be loaded by either of the others. The storage
choice does not add another level or a storage-type tag to the TOML.

## Store values in std::any

`std::any` can hold different copyable types without listing them in its own
type declaration. The tagged binding still lists the cases it can load and save.
Application code uses checked `std::any_cast` calls to find the stored type.

Replace `main.cpp` with this version; keep the same header and input:

```cpp
#include "transforms.hpp"
#include <any>
#include <iostream>
#include <vector>

struct Settings
{
    std::vector<std::any> transforms;
};

double evaluate(const Settings& settings)
{
    double result = 1.0;
    for (const auto& transform : settings.transforms)
    {
        if (const auto* shift = std::any_cast<Shift>(&transform))
            result = shift->apply(result);
        else if (const auto* scale = std::any_cast<Scale>(&transform))
            result = scale->apply(result);
        else
            throw tiny_schema::Error("Unsupported transform in std::any");
    }
    return result;
}

int main()
{
    using namespace tiny_schema;

    auto transforms = tagged<std::any>("kind")
        .add_case("shift", shift_binding())
        .add_case("scale", scale_binding());

    auto binding = bind<Settings>()
        .field(Field::Table("transforms", transforms.schema()).array(),
               member(&Settings::transforms).convert_with(transforms));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << "Result: " << evaluate(settings) << '\n';
        tiny_schema::toml::write_file(settings, "effective.toml", binding);

        auto restored = tiny_schema::toml::load("effective.toml", binding);
        std::cout << "Reloaded: " << evaluate(restored) << '\n';
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

The mapping and load/save calls follow the same pattern as the variant version.
The differences are the member type, `tagged<std::any>()`, and application access
inside `evaluate()`.

The pointer form of `std::any_cast` returns null for a different stored type.
Adding a transformation here requires another dispatch branch as well as a
binding case. An empty `std::any`, or one holding an unregistered type, cannot
be saved by this binding.

## Use an application wrapper

Suppose application code should call `transform.apply(x)` directly. An
`AnyTransform` wrapper can expose that operation while hiding the concrete type.
It also provides `target<T>()`, returning a pointer to a stored `T` or null.

The bridge to tiny_schema has two operations:

- `wrap<T>()` puts a loaded payload into the wrapper.
- `get_if<T>()` recovers the payload when saving.

Use this `main.cpp` with the shared `transforms.hpp` and the complete
[`any_transform.hpp` implementation below](#implement-the-wrapper):

```cpp
#include "transforms.hpp"
#include "any_transform.hpp"
#include <iostream>
#include <utility>
#include <vector>

struct TransformStorage
{
    template <class T>
    AnyTransform wrap(T value) const
    {
        return AnyTransform{std::move(value)};
    }

    template <class T>
    const T* get_if(const AnyTransform& value) const
    {
        return value.target<T>();
    }
};

struct Settings
{
    std::vector<AnyTransform> transforms;
};

double evaluate(const Settings& settings)
{
    double result = 1.0;
    for (const auto& transform : settings.transforms)
        result = transform.apply(result);
    return result;
}

int main()
{
    using namespace tiny_schema;

    auto transforms = tagged<AnyTransform>("kind", TransformStorage{})
        .add_case("shift", shift_binding())
        .add_case("scale", scale_binding());

    auto binding = bind<Settings>()
        .field(Field::Table("transforms", transforms.schema()).array(),
               member(&Settings::transforms).convert_with(transforms));

    try
    {
        auto settings = tiny_schema::toml::load("input.toml", binding);
        std::cout << "Result: " << evaluate(settings) << '\n';
        tiny_schema::toml::write_file(settings, "effective.toml", binding);

        auto restored = tiny_schema::toml::load("effective.toml", binding);
        std::cout << "Reloaded: " << evaluate(restored) << '\n';
    }
    catch (const Error& error)
    {
        std::cerr << format_error(error) << '\n';
        return 1;
    }
}
```

The tagged binding owns the tags and payload bindings. `TransformStorage` only
adapts ownership and access; it does not define schemas or serialization rules.

### Implement the wrapper

Save this as `any_transform.hpp`. Each `Model<T>` owns a concrete object and
forwards `apply()` to it. Checked `target<T>()` access lets the storage adapter
find that object when saving.

```cpp
#pragma once
#include <concepts>
#include <memory>
#include <utility>

class AnyTransform
{
    struct Interface
    {
        virtual ~Interface() = default;
        virtual double apply(double x) const = 0;
    };

    template <class T>
    struct Model : Interface
    {
        explicit Model(T value) : value(std::move(value)) {}
        double apply(double x) const override { return value.apply(x); }
        T value;
    };

    std::unique_ptr<Interface> object_;

  public:
    template <class T>
        requires (!std::same_as<T, AnyTransform>)
    explicit AnyTransform(T value)
        : object_(std::make_unique<Model<T>>(std::move(value)))
    {}

    double apply(double x) const { return object_->apply(x); }

    template <class T>
    const T* target() const
    {
        const auto* model = dynamic_cast<const Model<T>*>(object_.get());
        return model ? &model->value : nullptr;
    }
};
```

This wrapper is move-only and has no default constructor. The vector can still
own the objects returned by the binding. Its internal implementation uses RTTI;
`Shift` and `Scale` themselves need no inheritance or library-specific methods.
A wrapper exposing only `apply()` would also need checked payload access to
support saving.

## Try invalid input

Try `kind = "unknown"` or a negative scale factor: every version rejects the
input. When saving, exactly one registered case must match the stored payload.
An unregistered type fails, and registering the same payload type under two
tags makes saving ambiguous.

For adapter requirements and the default-adapter customization point, see
[tagged storage](../advanced/tagged.md#tagged-bindings-and-storage).

[Previous: Choose different configuration types with a tag](tagged-configurations.md) ·
[Next: Load a recursive tree](recursive-configurations.md)
