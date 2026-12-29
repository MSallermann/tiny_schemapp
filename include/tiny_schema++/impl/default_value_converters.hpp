// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/**
 * @file
 * @brief Default converters for scalars, domain objects, and explicitly supported containers.
 *
 * Defaults cover scalars, schema values, Config, domain conversion methods,
 * supported standard containers, and Tensor. They select representations from
 * the requested C++ type, independently of schema declarations. Applications
 * customize converter<T> or supply a local converter.
 */
#include "value_converters.hpp"
#include "config.hpp"

namespace tiny_schema
{
namespace detail
{
/** @internal @brief Detects a domain writer for the supplied default converter. */
template <typename T>
concept ConvertibleToConfig = requires(const T& value) {
    { value.to_config() } -> std::same_as<Config>;
};

/** @internal @brief Detects a domain factory for the supplied default converter. */
template <typename T>
concept ConstructibleFromConfig = requires(const Config& config) {
    { T::from_config(config) } -> std::same_as<T>;
};
}  // namespace detail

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
 * The primary template has no operations. Specializations provide the supported
 * directions explicitly; borrowed strings and spans can be written but not read.
 * Write-only getters can be used in records with a custom construct() callback.
 * @see ValueConverterFor, make_converter
 */
template <typename T, typename Enable>
struct converter
{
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
        if constexpr (std::is_integral_v<T> && !std::same_as<T, bool>)
        {
            if (!std::in_range<std::int64_t>(value))
                throw Error(
                    "Integral value is outside tiny_schema's supported signed 64-bit range");
            return Value{Scalar{static_cast<std::int64_t>(value)}};
        }
        else if constexpr (std::is_floating_point_v<T>)
        {
            // Scalar storage uses double; wider floating-point inputs must fit.
            if constexpr (std::numeric_limits<T>::max() > std::numeric_limits<double>::max())
            {
                if (value < std::numeric_limits<double>::lowest() ||
                    value > std::numeric_limits<double>::max())
                    throw Error(
                        "Floating-point value is outside tiny_schema's supported double range");
            }
            return Value{Scalar{static_cast<double>(value)}};
        }
        else
            return Value{Scalar{value}};
    }
};

/** @brief Copies borrowed string storage into an owned scalar; reading uses std::string. */
template <typename T>
    requires(std::same_as<T, std::string_view> || std::same_as<T, const char*> ||
             std::same_as<T, char*> ||
             (std::is_array_v<T> && std::same_as<std::remove_extent_t<T>, char>))
struct converter<T>
{
    Value write(const T& value) const
    {
        return Value{Scalar{std::string{value}}};
    }
};

/** @brief Copies span elements with their default converters; reading requires owning storage. */
template <typename T, std::size_t Extent>
struct converter<std::span<T, Extent>>
{
    Value write(std::span<T, Extent> values) const
    {
        ArrayValue result;
        result.reserve(values.size());
        for (const auto& value : values) result.push_back(to_value(value));
        return Value{std::move(result)};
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
        return Value{value};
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
 * @brief Converts domain types through their from_config() and/or to_config() methods.
 *
 * Reading supplies an owning child Config and does not call T::schema().
 * Writing uses T::to_config() when available. External converter<T>
 * specializations and local converters do not require these domain methods.
 */
template <typename T>
    requires(detail::ConstructibleFromConfig<T> || detail::ConvertibleToConfig<T>)
struct converter<T>
{
    T read(ValueView view) const
        requires detail::ConstructibleFromConfig<T>
    {
        return T::from_config(converter<Config>{}.read(view));
    }
    Value write(const T& value) const
        requires detail::ConvertibleToConfig<T>
    {
        return Value{value.to_config().values()};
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
        if (detail::tensor_element_count(value.shape()) != value.data().size())
            throw Error("Tensor shape does not match its stored element count");
        return detail::tensor_to_nested_values(
            value.shape(), detail::tensor_row_major_strides(value.shape()),
            [&](std::size_t offset) { return to_value(value.data()[offset]); });
    }
};

/** @brief Converts an ordered sequence, recursively using default or local element conversion. */
template <typename T, typename Allocator>
struct converter<std::vector<T, Allocator>>
{
    using container_type = std::vector<T, Allocator>;

    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {}) const
    {
        const auto array = view.as_array();
        container_type result;
        result.reserve(array.size());
        for (auto element : array) result.push_back(element.template as<T>(conversion));
        return result;
    }

    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {}) const
    {
        ArrayValue result;
        result.reserve(value.size());
        for (const auto& element : value) result.push_back(to_value(element, conversion));
        return Value{std::move(result)};
    }
};

/** @brief Converts a fixed array, checking its extent without requiring default-constructible
 * elements. */
template <typename T, std::size_t N>
struct converter<std::array<T, N>>
{
    using container_type = std::array<T, N>;

    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {}) const
    {
        const auto array = view.as_array();
        if (array.size() != N)
            throw Error("Wrong array length at '" + std::string{view.path()} + "'");
        return [&]<std::size_t... I>(std::index_sequence<I...>)
        {
            return container_type{array[I].template as<T>(conversion)...};
        }(std::make_index_sequence<N>{});
    }

    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {}) const
    {
        ArrayValue result;
        result.reserve(value.size());
        for (const auto& element : value) result.push_back(to_value(element, conversion));
        return Value{std::move(result)};
    }
};

/** @brief Converts a string-keyed table; comparator, hash, and allocator state are
 * default-constructed. */
template <typename T, typename Compare, typename Allocator>
struct converter<std::map<std::string, T, Compare, Allocator>>
{
    using container_type = std::map<std::string, T, Compare, Allocator>;

    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {}) const
    {
        container_type result;
        for (auto entry : view.as_table())
            result.emplace(std::string{entry.key}, entry.value.template as<T>(conversion));
        return result;
    }

    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {}) const
    {
        TableValue result;
        result.reserve(value.size());
        for (const auto& [key, element] : value) result.emplace(key, to_value(element, conversion));
        return Value{std::move(result)};
    }
};

/** @brief Converts a string-keyed table; comparator, hash, and allocator state are
 * default-constructed. */
template <typename T, typename Hash, typename Equal, typename Allocator>
struct converter<std::unordered_map<std::string, T, Hash, Equal, Allocator>>
{
    using container_type = std::unordered_map<std::string, T, Hash, Equal, Allocator>;

    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {}) const
    {
        const auto table = view.as_table();
        container_type result;
        result.reserve(table.size());
        for (auto entry : table)
            result.emplace(std::string{entry.key}, entry.value.template as<T>(conversion));
        return result;
    }

    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {}) const
    {
        TableValue result;
        result.reserve(value.size());
        for (const auto& [key, element] : value) result.emplace(key, to_value(element, conversion));
        return Value{std::move(result)};
    }
};

}  // namespace tiny_schema
