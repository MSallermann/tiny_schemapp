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
 * Bindings own copies, so callbacks used in bindings must be copyable. Reads,
 * writes, and container composition borrow converters for the duration of a call.
 * Captured references must outlive the converter.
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
 * @brief Checks reading in the requested direction, including container composition.
 * Container converters use this recursively to expose read() only when their
 * elements can be read. An explicit converter for the complete T takes precedence.
 */
template <typename T, typename Conversion>
concept ReadableAs = requires(const Conversion& c, ValueView v) {
    { c.read(v) } -> std::same_as<T>;
} || requires(const Conversion& c, ValueView v) {
    { converter<T>{}.read(v, c) } -> std::same_as<T>;
};

/** @internal @brief Checks writing independently of whether a reader exists. */
template <typename T, typename Conversion>
concept WritableAs = requires(const Conversion& c, const T& v) {
    { c.write(v) } -> std::same_as<Value>;
} || requires(const Conversion& c, const T& v) {
    { converter<T>{}.write(v, c) } -> std::same_as<Value>;
};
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
    if constexpr (requires {
                      { conversion.write(value) } -> std::same_as<Value>;
                  })
        return conversion.write(value);
    else
        return converter<T>{}.write(value, conversion);
}
}  // namespace tiny_schema
