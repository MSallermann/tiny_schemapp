// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/**
 * @file
 * @brief Public converter contract and adapters for caller-supplied callbacks.
 *
 * Use converter<T> for a type's default representation, or make_converter<T>()
 * for a local representation. Config, value views, bindings, and value builders
 * share this contract. Supplied type mappings and container composition are in
 * default_value_converters.hpp; schema.hpp includes both headers.
 */
#include "value_view.hpp"

namespace tiny_schema
{
/**
 * @brief Tests whether a const converter reads T from a view and writes T to Value.
 *
 * Both return types must match exactly. This checks signatures, not round-trip
 * correctness or schema compatibility. Conversion does not infer a schema;
 * callers declare constraints separately through Field and Schema.
 * @tparam Converter A converter object type, including a record or tagged binding.
 * @tparam T The complete application value being converted.
 */
template <typename Converter, typename T>
concept ValueConverterFor = requires(const Converter& conversion, ValueView view, const T& value) {
    { conversion.read(view) } -> std::same_as<T>;
    { conversion.write(value) } -> std::same_as<Value>;
};

/**
 * @brief Converter owning a read callback and a write callback by value.
 *
 * Normally created with make_converter<T>(). Both callbacks must be callable
 * through const references. read() borrows its input view for the call; write()
 * returns owned schema storage. Exceptions from callbacks propagate unchanged.
 */
template <typename T, typename Read, typename Write>
struct ValueConverter
{
    Read reader;
    Write writer;
    T read(ValueView view) const
    {
        return std::invoke(reader, view);
    }
    Value write(const T& value) const
    {
        return std::invoke(writer, value);
    }
};

/**
 * @brief Creates a local converter without modifying T or specializing converter<T>.
 * @param read Callable taking ValueView and returning T.
 * @param write Callable taking const T& and returning Value.
 * @return An object owning both callbacks, usable with get<T>(), as<T>(),
 *         to_value(value, conversion), and binding fields.
 *
 * Bindings and nested container adapters copy converter objects, so callbacks
 * used there must be copyable. Captured references must outlive the converter.
 * @code
 * auto distance = make_converter<Distance>(
 *     [](ValueView v) { return Distance{v.as<double>()}; },
 *     [](const Distance& d) { return to_value(d.value()); });
 * auto d = config.get<Distance>("distance", distance);
 * @endcode
 */
template <typename T, typename Read, typename Write>
auto make_converter(Read read, Write write)
{
    return ValueConverter<T, Read, Write>{std::move(read), std::move(write)};
}

namespace detail
{
/**
 * @internal
 * @brief Dispatches a local converter for a complete destination type.
 *
 * The defaults header specializes this helper for recursive container conversion.
 * This is library plumbing, not an application customization point: applications
 * specialize converter<T> or pass a converter object instead.
 */
template <typename T, typename Conversion>
struct ConverterAdapter
{
    static constexpr bool supported = ValueConverterFor<Conversion, T>;

    static auto adapt(Conversion conversion)
    {
        static_assert(supported,
                      "The converter must match the value type or its container elements");
        return conversion;
    }
};

/// @internal Whether direct conversion or a supplied composition rule supports T.
template <typename T, typename Conversion>
inline constexpr bool locally_convertible = ConverterAdapter<T, Conversion>::supported;

/// @internal Selects direct conversion first, otherwise a supported container adapter.
template <typename T, typename Conversion>
auto adapt_value_converter(Conversion conversion)
{
    return ConverterAdapter<T, Conversion>::adapt(std::move(conversion));
}
}  // namespace detail

/**
 * @brief Serializes a value using an explicit local converter.
 *
 * A converter for the complete T takes precedence. With the provided defaults,
 * an element converter can also compose through vectors, fixed arrays, and maps.
 * Schema validation is the converter's responsibility; bindings validate their
 * schemas, while a plain callback converter need not. Exceptions propagate.
 */
template <typename T, typename Converter>
Value to_value(const T& value, const Converter& conversion)
{
    return detail::adapt_value_converter<T>(conversion).write(value);
}
}  // namespace tiny_schema
