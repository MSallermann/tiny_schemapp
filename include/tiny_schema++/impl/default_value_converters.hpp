// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/**
 * @file
 * @brief Supplied converter<T> implementations and internal container adapters.
 *
 * Defaults cover scalars, schema values, Config, domain conversion methods,
 * supported standard containers, and Tensor. They select representations from
 * the requested C++ type, independently of schema declarations. Applications
 * customize converter<T>; the traits in detail are implementation-only.
 */
#include "value_converters.hpp"
#include "config.hpp"

namespace tiny_schema
{
/**
 * @brief Public customization point for a type's default value representation.
 * @tparam T Application or library value type.
 * @tparam Enable Optional parameter for conditional specializations; defaults to void.
 *
 * A specialization normally provides const read(ValueView) -> T and
 * write(const T&) -> Value operations. Define it before first use, outside the
 * application type. It is shared by Config::get<T>(), ValueView::as<T>(),
 * to_value(), builders, and automatic binding fields.
 *
 * This primary template supplies only a write fallback for types supported by
 * the low-level writer, such as strings, spans, and objects with to_config().
 * It does not invent a reader for an arbitrary type. Write-only getters can be
 * used in records whose loading is handled by a custom construct() callback.
 * @see ValueConverterFor, make_converter
 */
template <typename T, typename Enable>
struct converter
{
    Value write(const T& value) const
    {
        return detail::write_value(value);
    }
};

/// @brief Default scalar conversion; reads check scalar kind and destination range.
template <typename T>
    requires(std::is_arithmetic_v<T> || std::same_as<T, std::string>)
struct converter<T>
{
    T read(ValueView view) const
    {
        if (!view.value().holds<Scalar>())
            throw Error("Expected a scalar at '" + std::string{view.path()} + "'");
        return detail::read_scalar<T>(view.value().get<Scalar>(), view.path());
    }
    Value write(const T& value) const
    {
        return detail::write_value(value);
    }
};

/// @brief Copies a complete value, including owned nested arrays and tables.
template <>
struct converter<Value>
{
    Value read(ValueView view) const
    {
        return view.value();
    }
    Value write(const Value& value) const
    {
        return value;
    }
};

/// @brief Copies a scalar; reading an array or table throws Error.
template <>
struct converter<Scalar>
{
    Scalar read(ValueView view) const
    {
        if (!view.value().holds<Scalar>())
            throw Error("Expected a scalar at '" + std::string{view.path()} + "'");
        return view.value().get<Scalar>();
    }
    Value write(const Scalar& value) const
    {
        return detail::write_value(value);
    }
};

/**
 * @brief Copies a table into an owning Config without applying another schema.
 *
 * Reads from an existing Config retain its normalized values and defaults.
 * Reading a raw table view does not validate it. Writing copies stored values.
 * @throws Error If the input view is not a table.
 */
template <>
struct converter<Config>
{
    Config read(ValueView view) const
    {
        view.as_table();
        return Config(view.value().get<TableValue>());
    }
    Value write(const Config& value) const
    {
        return Value{value.values()};
    }
};

/**
 * @brief Default adapter for types exposing static T::from_config(const Config&).
 *
 * Reading supplies an owning child Config and does not call T::schema().
 * Writing uses T::to_config() when available. External converter<T>
 * specializations and local converters do not require these domain methods.
 */
template <ConstructibleFromConfig T>
struct converter<T>
{
    T read(ValueView view) const
    {
        return T::from_config(converter<Config>{}.read(view));
    }
    Value write(const T& value) const
    {
        return detail::write_value(value);
    }
};

/**
 * @brief Converts rectangular nested scalar arrays to owning row-major tensors.
 *
 * Reading checks the rank and every row's length, even without a schema. Axes
 * beyond an empty axis have extent zero because the input cannot describe them.
 */
template <typename T, std::size_t Rank>
struct converter<Tensor<T, Rank>>
{
    Tensor<T, Rank> read(ValueView view) const
        requires(std::is_arithmetic_v<T> || std::same_as<T, std::string>)
    {
        std::array<std::optional<std::size_t>, Rank> dimensions{};
        std::vector<T> data;
        // Each depth shares one extent across all rows; leaves use scalar converters.
        auto visit = [&](ValueView current, std::size_t depth, auto&& self) -> void
        {
            if (depth == Rank)
            {
                data.push_back(current.template as<T>());
                return;
            }
            const auto entries = current.as_array();
            if (!dimensions[depth].has_value())
                dimensions[depth] = entries.size();
            else if (*dimensions[depth] != entries.size())
                throw Error("Tensor dimension " + std::to_string(depth) + " at '" +
                            std::string{current.path()} + "' is not rectangular");
            for (auto entry : entries) self(entry, depth + 1, self);
        };
        visit(view, 0, visit);
        typename Tensor<T, Rank>::shape_type shape{};
        for (std::size_t dimension = 0; dimension < Rank; ++dimension)
            shape[dimension] = dimensions[dimension].value_or(0);
        return Tensor<T, Rank>{shape, std::move(data)};
    }

    Value write(const Tensor<T, Rank>& value) const
    {
        return detail::write_value(value);
    }
};

namespace detail
{
/// @internal Categories used to share the supplied container implementations.
enum class ValueShape
{
    leaf,
    vector,
    array,
    map
};

/**
 * @internal
 * @brief Describes supported container types for the built-in converters.
 *
 * Specializations expose shape, element, and, where applicable, size or rank.
 * The primary template marks all other types as leaves. This is explicit type
 * classification, not reflection or schema inference. It is not public API:
 * adapt application containers with converter<T> or a local converter instead
 * of specializing this trait.
 */
template <typename T>
struct ValueContainer
{
    static constexpr auto shape = ValueShape::leaf;
};

template <typename T, typename Allocator>
struct ValueContainer<std::vector<T, Allocator>>
{
    static constexpr auto shape = ValueShape::vector;
    using element = T;
};

template <typename T, std::size_t N>
struct ValueContainer<std::array<T, N>>
{
    static constexpr auto shape = ValueShape::array;
    static constexpr auto size = N;
    using element = T;
};

template <typename T, typename Compare, typename Allocator>
struct ValueContainer<std::map<std::string, T, Compare, Allocator>>
{
    static constexpr auto shape = ValueShape::map;
    using element = T;
};

template <typename T, typename Hash, typename Equal, typename Allocator>
struct ValueContainer<std::unordered_map<std::string, T, Hash, Equal, Allocator>>
{
    static constexpr auto shape = ValueShape::map;
    using element = T;
};

/**
 * @internal
 * @brief Builds owned container storage using the supplied element-reading policy.
 *
 * Fixed arrays check their extent and construct elements directly (no default
 * element constructor is required). Maps preserve keys, not iteration order.
 * Allocator/comparator/hash state is default-constructed, not deserialized.
 */
template <typename T, typename Elements>
T read_container(ValueView view, const Elements& elements)
{
    using Container = ValueContainer<T>;
    if constexpr (Container::shape == ValueShape::vector || Container::shape == ValueShape::array)
    {
        const auto array = view.as_array();
        auto read = [&](std::size_t index)
        { return elements.template read<typename Container::element>(array[index]); };
        if constexpr (Container::shape == ValueShape::vector)
        {
            T result;
            result.reserve(array.size());
            for (std::size_t i = 0; i < array.size(); ++i) result.push_back(read(i));
            return result;
        }
        else
        {
            if (array.size() != Container::size)
                throw Error("Wrong array length at '" + std::string{view.path()} + "'");
            return [&]<std::size_t... I>(std::index_sequence<I...>)
            { return T{read(I)...}; }(std::make_index_sequence<Container::size>{});
        }
    }
    else if constexpr (Container::shape == ValueShape::map)
    {
        T result;
        for (const auto& entry : view.as_table())
            result.emplace(std::string{entry.key},
                           elements.template read<typename Container::element>(entry.value));
        return result;
    }
}

/// @internal Writes each array element or map value with the supplied converter.
template <typename T, typename Elements>
Value write_container(const T& value, const Elements& elements)
{
    using Container = ValueContainer<T>;
    if constexpr (Container::shape == ValueShape::vector || Container::shape == ValueShape::array)
    {
        ArrayValue result;
        result.reserve(value.size());
        for (const auto& element : value) result.push_back(elements.write(element));
        return Value{std::move(result)};
    }
    else if constexpr (Container::shape == ValueShape::map)
    {
        TableValue result;
        for (const auto& [key, element] : value) result.emplace(key, elements.write(element));
        return Value{std::move(result)};
    }
}

/// @internal Element policy selecting each element type's converter<T>.
struct DefaultElements
{
    template <typename T>
    T read(ValueView view) const
    {
        return view.template as<T>();
    }
    template <typename T>
    Value write(const T& value) const
    {
        return converter<T>{}.write(value);
    }
};

/// @internal Keeps write-only containers from advertising automatic reading.
template <typename T>
inline constexpr bool default_readable = []
{
    using Container = ValueContainer<T>;
    if constexpr (Container::shape == ValueShape::leaf)
        return requires(ValueView view) {
            { converter<T>{}.read(view) } -> std::same_as<T>;
        };
    else
        return requires(ValueView view) {
            {
                converter<typename Container::element>{}.read(view)
            } -> std::same_as<typename Container::element>;
        };
}();
}  // namespace detail

/**
 * @brief Default converter for vectors, fixed arrays, and string-keyed maps.
 *
 * Arrays and maps recursively use each element's default converter. Fixed arrays
 * check their C++ extent even without a schema constraint. Conversion checks
 * representation; it does not apply a schema.
 */
template <typename T>
    requires(detail::ValueContainer<T>::shape != detail::ValueShape::leaf)
struct converter<T>
{
    T read(ValueView view) const
        requires detail::default_readable<T>
    {
        return detail::read_container<T>(view, detail::DefaultElements{});
    }
    Value write(const T& value) const
    {
        return detail::write_container(value, detail::DefaultElements{});
    }
};

namespace detail
{
/// @internal Applies the same explicit converter recursively at matching leaves.
template <typename Conversion>
struct LocalElements
{
    Conversion conversion;
    template <typename T>
    T read(ValueView view) const
    {
        return view.template as<T>(conversion);
    }
    template <typename T>
    Value write(const T& value) const
    {
        return adapt_value_converter<T>(conversion).write(value);
    }
};

/// @internal Owns an element converter and presents the complete container contract.
template <typename T, typename Conversion>
struct ContainerConversion
{
    Conversion conversion;
    T read(ValueView view) const
    {
        return read_container<T>(view, LocalElements<Conversion>{conversion});
    }
    Value write(const T& value) const
    {
        return write_container(value, LocalElements<Conversion>{conversion});
    }
};

/**
 * @internal
 * @brief Composes a local converter only when it does not already convert all of T.
 *
 * Recursive composition supports vectors, fixed arrays, and string-keyed maps.
 * Tensors require a converter for the complete tensor or the scalar defaults.
 */
template <typename T, typename Conversion>
    requires(!ValueConverterFor<Conversion, T> && (ValueContainer<T>::shape == ValueShape::vector ||
                                                   ValueContainer<T>::shape == ValueShape::array ||
                                                   ValueContainer<T>::shape == ValueShape::map))
struct ConverterAdapter<T, Conversion>
{
    static constexpr bool supported =
        locally_convertible<typename ValueContainer<T>::element, Conversion>;

    static auto adapt(Conversion conversion)
    {
        static_assert(supported,
                      "The converter must match the value type or its container elements");
        return ContainerConversion<T, Conversion>{std::move(conversion)};
    }
};
}  // namespace detail
}  // namespace tiny_schema
