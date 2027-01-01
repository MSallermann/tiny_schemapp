// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/**
 * @file
 * @brief Public converter contract, callback adapters, and value serialization entry points.
 *
 * Use converter<T> for a type's default representation, or make_converter<T>()
 * for a local representation. Config, value views, bindings, and value builders
 * share this contract. Both to_value() overloads are defined here. Supplied type
 * mappings and container composition are in default_value_converters.hpp;
 * table, array, and tensor builders are in value_builders.hpp.
 */
#include "value_view.hpp"

namespace tiny_schema
{
/**
 * @brief Public customization point for a type's default value representation.
 * @tparam T Application or library value type.
 * @tparam Enable Optional parameter for conditional specializations; defaults to void.
 *
 * A specialization normally provides const read(ValueView) -> T and
 * write(const T&) -> Value operations. Each operation may also accept a trailing
 * const ReadContext& or const WriteContext&, respectively. Define it before first use, outside the
 * application type. It is shared by Config::get<T>(), ValueView::as<T>(),
 * to_value(), builders, and automatic binding fields.
 *
 * The primary template has no operations. Specializations provide the supported
 * directions explicitly; borrowed strings and spans can be written but not read.
 * Write-only getters can be used in records with a custom construct() callback.
 * @see ValueConverterFor, make_converter
 */
template <typename T, typename Enable>
struct converter
{
};

/**
 * @brief Tests whether a const converter reads T from a view and writes T to Value.
 *
 * Operations may also accept a trailing const ReadContext& / const WriteContext&.
 * Both return types must match exactly. This checks signatures, not round-trip
 * correctness or schema compatibility. Conversion does not infer a schema;
 * callers declare constraints separately through Field and Schema.
 * @tparam Converter A converter object type, including a record or tagged binding.
 * @tparam T The complete application value being converted.
 */
template <typename Converter, typename T>
concept ValueConverterFor =
    (
        requires(const Converter& c, ValueView v) {
            { c.read(v) } -> std::same_as<T>;
        } ||
        requires(const Converter& c, ValueView v, const ReadContext& context) {
            { c.read(v, context) } -> std::same_as<T>;
        }) &&
    (
        requires(const Converter& c, const T& v) {
            { c.write(v) } -> std::same_as<Value>;
        } ||
        requires(const Converter& c, const T& v, const WriteContext& context) {
            { c.write(v, context) } -> std::same_as<Value>;
        });

/**
 * @brief Converter owning a read callback and a write callback by value.
 *
 * Normally created with make_converter<T>(). Both callbacks must be callable
 * through const references. read() borrows its input view for the call; write()
 * returns owned schema storage. Exceptions from callbacks propagate unchanged.
 * @tparam T Application value returned by the reader and accepted by the writer.
 * @tparam Read Callable type stored as reader; inferred by make_converter().
 * @tparam Write Callable type stored as writer; inferred by make_converter().
 */
template <typename T, typename Read, typename Write>
struct ValueConverter
{
    static_assert(std::is_invocable_r_v<T, const Read&, ValueView&> ||
                      std::is_invocable_r_v<T, const Read&, ValueView&, const ReadContext&>,
                  "tiny_schema: make_converter<T>() reader must be callable as const with "
                  "ValueView (optionally followed by const ReadContext&) and return a value "
                  "compatible with T");
    static_assert(
        std::is_invocable_r_v<Value, const Write&, const T&> ||
            std::is_invocable_r_v<Value, const Write&, const T&, const WriteContext&>,
        "tiny_schema: make_converter<T>() writer must be callable as const with const T& "
        "(optionally followed by const WriteContext&) and return a value compatible with Value");

    Read reader;
    Write writer;
    /**
     * @brief Invokes the stored reader to construct an application value.
     * @param view Borrowed input and diagnostic path, valid for the duration of the call.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return The T returned by reader; any borrowing must be documented by that callback.
     * No additional schema checks or exception wrapping are performed here.
     * ValueView::as<T>() supplies diagnostic wrapping when used as the entry point.
     */
    T read(ValueView view, const ReadContext& context = {}) const
    {
        if constexpr (std::is_invocable_r_v<T, const Read&, ValueView&, const ReadContext&>)
            return std::invoke(reader, view, context);
        else if constexpr (std::is_invocable_r_v<T, const Read&, ValueView&>)
            return std::invoke(reader, view);
        else
            throw Error("Invalid converter reader");
    }
    /**
     * @brief Invokes the stored writer to produce a schema value.
     * @param value Application object borrowed for the call.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return The owned Value produced by writer; the callback defines its representation.
     * Validation and exception handling are the writer's responsibility.
     */
    Value write(const T& value, const WriteContext& context = {}) const
    {
        if constexpr (std::is_invocable_r_v<Value, const Write&, const T&, const WriteContext&>)
            return std::invoke(writer, value, context);
        else if constexpr (std::is_invocable_r_v<Value, const Write&, const T&>)
            return std::invoke(writer, value);
        else
            throw Error("Invalid converter writer");
    }
};

/**
 * @brief Creates a local converter without modifying T or specializing converter<T>.
 * @tparam T Complete application type represented by this converter.
 * @tparam Read Read callback type, inferred from read.
 * @tparam Write Write callback type, inferred from write.
 * @param read Callable taking ValueView, optionally const ReadContext&, and returning T.
 * @param write Callable taking const T&, optionally const WriteContext&, and returning Value.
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
/** @internal @brief Keeps factory resolution deferred, with independent read/write state. */
template <typename T, typename Factory>
struct DeferredConverter
{
    Factory reader_factory;
    Factory writer_factory;

    T read(ValueView view, const ReadContext& context = {}) const
    {
        if constexpr (requires {
                          accept_return<T>(std::invoke(reader_factory).read(view, context));
                      })
            return std::invoke(reader_factory).read(view, context);
        else if constexpr (requires { accept_return<T>(std::invoke(reader_factory).read(view)); })
            return std::invoke(reader_factory).read(view);
        else
            throw Error("Invalid deferred converter reader");
    }

    Value write(const T& value, const WriteContext& context = {}) const
    {
        if constexpr (requires {
                          accept_return<Value>(std::invoke(writer_factory).write(value, context));
                      })
            return std::invoke(writer_factory).write(value, context);
        else if constexpr (requires {
                               accept_return<Value>(std::invoke(writer_factory).write(value));
                           })
            return std::invoke(writer_factory).write(value);
        else
            throw Error("Invalid deferred converter writer");
    }
};
}  // namespace detail

/**
 * @brief Resolves a converter only when reading or writing, allowing mutual recursion.
 * @tparam T Converted record type, explicit so its binding can be forward-declared.
 * @param factory Copyable callable returning a converter or a reference to one.
 * The factory is never called during binding construction. It must return a completed
 * converter when used; any captured references must outlive this adapter.
 * Returned converters follow the usual read/write contract and container composition.
 * @code
 * auto child = defer_converter<Child>([]() -> const auto& { return child_binding(); });
 * @endcode
 */
template <typename T, typename Factory>
detail::DeferredConverter<T, Factory> defer_converter(Factory factory)
{
    if constexpr (!std::is_copy_constructible_v<Factory>)
        static_assert(std::is_copy_constructible_v<Factory>,
                      "tiny_schema: defer_converter<T>() factory must be copy constructible");
    else if constexpr (!std::is_invocable_v<const Factory&>)
        static_assert(std::is_invocable_v<const Factory&>,
                      "tiny_schema: defer_converter<T>() factory must be callable as const with no "
                      "arguments");
    else if constexpr (!(
                           requires(const Factory& f, ValueView view) {
                               detail::accept_return<T>(std::invoke(f).read(view));
                           } ||
                           requires(const Factory& f, ValueView view, const ReadContext& context) {
                               detail::accept_return<T>(std::invoke(f).read(view, context));
                           }))
        static_assert(
            detail::always_false_v<Factory>,
            "tiny_schema: defer_converter<T>() factory result must read ValueView into T");
    else if constexpr (!(
                           requires(const Factory& f, const T& value) {
                               detail::accept_return<Value>(std::invoke(f).write(value));
                           } ||
                           requires(const Factory& f, const T& value, const WriteContext& context) {
                               detail::accept_return<Value>(std::invoke(f).write(value, context));
                           }))
        static_assert(
            detail::always_false_v<Factory>,
            "tiny_schema: defer_converter<T>() factory result must write const T& into Value");
    else
        return {factory, factory};
    throw Error("Invalid deferred converter factory");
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
concept ReadableAs = requires(const Conversion& c, ValueView v, const ReadContext& context) {
    { c.read(v, context) } -> std::same_as<T>;
} || requires(const Conversion& c, ValueView v, const ReadContext& context) {
    { converter<T>{}.read(v, c, context) } -> std::same_as<T>;
} || requires(const Conversion& c, ValueView v) {
    { c.read(v) } -> std::same_as<T>;
} || requires(const Conversion& c, ValueView v) {
    { converter<T>{}.read(v, c) } -> std::same_as<T>;
};

/** @internal @brief Checks writing independently of whether a reader exists. */
template <typename T, typename Conversion>
concept WritableAs = requires(const Conversion& c, const T& v, const WriteContext& context) {
    { c.write(v, context) } -> std::same_as<Value>;
} || requires(const Conversion& c, const T& v, const WriteContext& context) {
    { converter<T>{}.write(v, c, context) } -> std::same_as<Value>;
} || requires(const Conversion& c, const T& v) {
    { c.write(v) } -> std::same_as<Value>;
} || requires(const Conversion& c, const T& v) {
    { converter<T>{}.write(v, c) } -> std::same_as<Value>;
};
}  // namespace detail

/**
 * @brief Serializes through converter<T>, returning an owned schema Value.
 * @tparam T Source type, inferred from value.
 * @param value Source object, borrowed during conversion.
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 * @return An independent scalar, array, or table as defined by converter<T>::write().
 *
 * Table and array builders use this same customization point recursively.
 * Conversion does not itself infer a schema; validation depends on the converter
 * (for example, a domain to_config() may validate). Exceptions propagate.
 * @code
 * auto values = to_value(std::vector<double>{1.0, 2.0});
 * auto text = to_value("output.dat"); // Copies the string into owned storage.
 * @endcode
 * @see make_converter, WriteContext
 */
template <typename T>
Value to_value(const T& value, const WriteContext& context = {})
{
    if constexpr (requires {
                      { converter<T>{}.write(value, context) } -> std::same_as<Value>;
                  })
        return converter<T>{}.write(value, context);
    else if constexpr (requires {
                           { converter<T>{}.write(value) } -> std::same_as<Value>;
                       })
        return converter<T>{}.write(value);
    else
    {
        static_assert(detail::always_false_v<T>,
                      "tiny_schema: no default value writer returning Value for this type. Define "
                      "converter<T>::write(const T&, const WriteContext&) const -> Value (context "
                      "may be omitted), or pass an explicit converter "
                      "(nested records use field(declaration, "
                      "member(pointer).convert_with(nested_binding))).");
        return Value{Null{}};
    }
}

/**
 * @brief Serializes a value using an explicit local converter.
 * @tparam T Source type, inferred from value.
 * @tparam Converter Conversion policy type, inferred from conversion.
 * @param value Source object, borrowed for the duration of the call.
 * @param conversion Reader/writer object or a write-only policy; must be callable
 *                   through a const reference. It is not retained.
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 * @return An owning Value as produced by the selected writer.
 *
 * A converter for the complete T takes precedence. With the provided defaults,
 * an element converter can also compose through vectors, fixed arrays, and maps.
 * Schema validation is the converter's responsibility; bindings validate their
 * schemas, while a plain callback converter need not. Exceptions propagate.
 * @code
 * auto payload = to_value(atom, atom_binding);
 * auto sequence = to_value(std::vector<Atom>{atom}, atom_binding);
 * @endcode
 */
template <typename T, typename Converter>
    requires(!std::same_as<Converter, WriteContext>)
Value to_value(const T& value, const Converter& conversion, const WriteContext& context = {})
{
    if constexpr (requires {
                      { conversion.write(value, context) } -> std::same_as<Value>;
                  })
        return conversion.write(value, context);
    else if constexpr (requires {
                           { conversion.write(value) } -> std::same_as<Value>;
                       })
        return conversion.write(value);
    else if constexpr (requires {
                           {
                               converter<T>{}.write(value, conversion, context)
                           } -> std::same_as<Value>;
                       })
        return converter<T>{}.write(value, conversion, context);
    else if constexpr (requires {
                           { converter<T>{}.write(value, conversion) } -> std::same_as<Value>;
                       })
        return converter<T>{}.write(value, conversion);
    else
    {
        static_assert(detail::always_false_v<T>,
                      "tiny_schema: no value writer for this type and converter. Define "
                      "converter<T>::write(const T&) const -> Value or pass a compatible converter "
                      "(nested records use field(declaration, "
                      "member(pointer).convert_with(nested_binding))).");
        return Value{Null{}};
    }
}
}  // namespace tiny_schema
