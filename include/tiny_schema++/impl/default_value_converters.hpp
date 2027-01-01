// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/**
 * @file
 * @brief Default converters for scalars, domain objects, and explicitly supported containers.
 *
 * Defaults cover scalars, schema values, Config, std::optional, domain conversion
 * methods, supported standard containers, and Tensor. They select representations
 * from the requested C++ type, independently of schema declarations. Applications
 * customize converter<T> or supply a local converter.
 */
#include "value_converters.hpp"
#include "value_builders.hpp"
#include "config.hpp"

namespace tiny_schema
{
namespace detail
{
/** @internal @brief Detects a domain writer for the supplied default converter. */
template <typename T>
concept ConvertibleToConfig = requires(const T& value) {
    { value.to_config() } -> std::same_as<Config>;
} || requires(const T& value, const WriteContext& context) {
    { value.to_config(context) } -> std::same_as<Config>;
};

/** @internal @brief Detects a domain factory for the supplied default converter. */
template <typename T>
concept ConstructibleFromConfig = requires(const Config& config) {
    { T::from_config(config) } -> std::same_as<T>;
} || requires(const Config& config, const ReadContext& context) {
    { T::from_config(config, context) } -> std::same_as<T>;
};
}  // namespace detail

/// @brief Default scalar conversion; reads check scalar kind and destination range.
template <typename T>
    requires(std::is_arithmetic_v<T> || std::same_as<T, std::string>)
struct converter<T>
{
    /**
     * @brief Reads one scalar into an owning arithmetic or string value.
     * @param view Scalar input and its diagnostic path, borrowed during the call.
     * @return The requested T; integers and floating-point values require their own
     *         stored kinds. No string parsing or conversion between scalar kinds is performed.
     * @throws Error For a non-scalar, incompatible kind, or value outside T's numeric range.
     * Range checking does not guarantee exact floating-point precision after narrowing.
     * Schema constraints, including finite-value checks, belong to Config validation.
     */
    T read(ValueView view) const
    {
        if (!view.value().holds<Scalar>())
            throw detail::ValueError(detail::type_mismatch(
                view.path(), detail::parameter_type_name(Type::single(detail::KindOf_t<T>{})),
                view.value()));
        return detail::read_scalar<T>(view.value().get<Scalar>(), view.path());
    }
    /**
     * @brief Copies an arithmetic or string value into its scalar representation.
     * @param value Input; integral types become int64_t, floating types double,
     *              while bool and std::string keep their distinct kinds.
     * @return An owning scalar Value, without applying field constraints.
     * @throws Error For integers outside signed 64-bit range or wider floating inputs
     *               outside double's range. Floating precision can be reduced by conversion.
     */
    Value write(const T& value) const
    {
        if constexpr (std::is_integral_v<T> && !std::same_as<T, bool>)
        {
            if (!detail::integral_in_range<std::int64_t>(value))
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
    /**
     * @brief Copies borrowed text into an owning string scalar.
     * @param value A string_view or a non-null, null-terminated C string/character array.
     * @return A Value that owns its text and can outlive the source.
     * A string_view preserves its explicit length. Reading borrowed string types is not
     * provided; request std::string with get/as instead.
     */
    Value write(const T& value) const
    {
        // A null C string cannot construct std::string; absence has its own Value representation.
        if constexpr (std::is_pointer_v<T>)
            if (!value)
                throw Error(
                    "A string value cannot be a null pointer; use Null or std::optional "
                    "to represent absence");
        return Value{Scalar{std::string{value}}};
    }
};

/** @brief Copies span elements with their default converters; reading requires owning storage. */
template <typename T, std::size_t Extent>
struct converter<std::span<T, Extent>>
{
    /**
     * @brief Copies span elements into an owning array using their default converters.
     * @param values Borrowed sequence, needed only during this call; order is preserved.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An array Value independent of the span and its storage.
     * Element-converter exceptions propagate. Reading into a span is not provided;
     * use an owning destination type or an application converter.
     */
    Value write(std::span<T, Extent> values, const WriteContext& context = {}) const
    {
        ArrayValue result;
        result.reserve(values.size());
        for (const auto& value : values) result.push_back(to_value(value, context));
        return Value{std::move(result)};
    }
};

/// @brief Copies a complete value, including owned nested arrays and tables.
template <>
struct converter<Value>
{
    /**
     * @brief Deep-copies a viewed value without converting its representation.
     * @param view Borrowed scalar, array, or table to copy.
     * @return An independent Value; changes to its nested storage do not affect the source.
     * No schema is applied, even when the source view contains raw parser output.
     */
    Value read(ValueView view) const
    {
        return view.value();
    }
    /**
     * @brief Deep-copies an existing schema value.
     * @param value Source tree, left unchanged.
     * @return An independent Value with the same scalar kinds and nested contents.
     * No schema validation or normalization is performed.
     */
    Value write(const Value& value) const
    {
        return value;
    }
};

/**
 * @brief Converts std::optional through an explicit null Value.
 *
 * Missing configuration entries are handled by Config::get() and binding setters;
 * an entry that is present with Null also reads as std::nullopt. Non-null values use
 * the default converter for T, or an explicitly supplied element converter.
 */
template <typename T>
struct converter<std::optional<T>>
{
    std::optional<T> read(ValueView view, const ReadContext& context = {}) const
        requires detail::ReadableAs<T, converter<T>>
    {
        if (view.value().holds<Null>())
            return std::nullopt;
        return view.template as<T>(context);
    }

    template <typename Conversion>
        requires detail::ReadableAs<T, Conversion>
    std::optional<T> read(ValueView view, const Conversion& conversion,
                          const ReadContext& context = {}) const
    {
        if (view.value().holds<Null>())
            return std::nullopt;
        return view.template as<T>(conversion, context);
    }

    Value write(const std::optional<T>& value, const WriteContext& context = {}) const
        requires detail::WritableAs<T, converter<T>>
    {
        return value ? to_value(*value, context) : Value{Null{}};
    }

    template <typename Conversion>
        requires detail::WritableAs<T, Conversion>
    Value write(const std::optional<T>& value, const Conversion& conversion,
                const WriteContext& context = {}) const
    {
        return value ? to_value(*value, conversion, context) : Value{Null{}};
    }
};

/// @brief Copies a scalar; reading an array or table throws Error.
template <>
struct converter<Scalar>
{
    /**
     * @brief Copies a scalar without selecting a particular primitive destination type.
     * @param view Borrowed input and path for errors.
     * @return The active Scalar variant, preserving its stored kind.
     * @throws Error If the input is an array or table.
     */
    Scalar read(ValueView view) const
    {
        if (!view.value().holds<Scalar>())
            throw detail::ValueError(detail::type_mismatch(view.path(), "a scalar", view.value()));
        return view.value().get<Scalar>();
    }
    /**
     * @brief Wraps a copied scalar as a Value.
     * @param value Source Scalar, whose active kind is preserved.
     * @return An owning scalar Value; no bounds or finite-value validation is performed.
     */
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
    /**
     * @brief Copies a table into a Config without applying another schema.
     * @param view Borrowed table, often a normalized child of an existing Config.
     * @return An owning Config preserving stored defaults and entries as they stand.
     * @throws Error If the input is not a table.
     * A raw-table input remains unvalidated. Use Config(raw, schema) or a binding when
     * this operation must enforce a contract.
     */
    Config read(ValueView view) const
    {
        view.as_table();
        return Config(view.value().get<TableValue>());
    }
    /**
     * @brief Copies a configuration's stored table into a Value.
     * @param value Source Config, borrowed without transferring ownership.
     * @return An independent table Value, including stored defaults.
     * No schema is retained by Config and no additional validation is performed here.
     */
    Value write(const Config& value) const
    {
        return Value{value.values()};
    }
};

/**
 * @brief Converts domain types through their from_config() and/or to_config() methods.
 *
 * Reading supplies an owning child Config and does not call T::schema().
 * Contextual domain methods take precedence; otherwise ordinary methods are used.
 * Writing uses T::to_config() when available. External converter<T>
 * specializations and local converters do not require these domain methods.
 */
template <typename T>
    requires(detail::ConstructibleFromConfig<T> || detail::ConvertibleToConfig<T>)
struct converter<T>
{
    /**
     * @brief Delegates table conversion to the domain type's static factory.
     * @param view Borrowed table to copy into the Config passed to T::from_config().
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return T as returned by the domain factory.
     * @throws Error If view is not a table or the factory fails. Factory exceptions
     *               are nested with the input location, even when the factory uses
     *               its own Config and therefore reports relative field paths.
     * Does not call T::schema(). The factory controls validation and must not retain
     * references to the temporary Config passed to it.
     */
    T read(ValueView view, const ReadContext& context = {}) const
        requires detail::ConstructibleFromConfig<T>
    {
        const auto config = converter<Config>{}.read(view);
        try
        {
            if constexpr (requires {
                              { T::from_config(config, context) } -> std::same_as<T>;
                          })
                return T::from_config(config, context);
            else
                return T::from_config(config);
        }
        catch (...)
        {
            // This is an application construction boundary, not container traversal.
            std::throw_with_nested(
                detail::ValueError(detail::value_location(view.path()) + ": construction failed."));
        }
    }
    /**
     * @brief Delegates serialization to the domain object's to_config() method.
     * @param value Borrowed application object with a const to_config() returning Config,
     *              optionally accepting const WriteContext&.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owning table Value transferred from the returned Config.
     * The domain method controls validation; its exceptions propagate unchanged.
     */
    Value write(const T& value, const WriteContext& context = {}) const
        requires detail::ConvertibleToConfig<T>
    {
        if constexpr (requires {
                          { value.to_config(context) } -> std::same_as<Config>;
                      })
            return Value{value.to_config(context).values()};
        else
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
    /**
     * @brief Converts a rectangular nested scalar array into an owning tensor.
     * @param view Nested array input, with exactly Rank dimensions.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return Tensor<T, Rank> containing flat row-major data and the observed shape.
     * @throws Error For wrong rank, jagged rows, incompatible scalar kinds, or scalar
     *               values outside T's range. No field schema is inferred.
     * Dimensions below an empty axis are reported as zero: nested array storage cannot
     * encode the lengths of children that do not exist.
     */
    Tensor<T, Rank> read(ValueView view, const ReadContext& context = {}) const
        requires(std::is_arithmetic_v<T> || std::same_as<T, std::string>)
    {
        detail::ArrayShape observed;
        std::vector<T> data;
        // Each depth shares one extent across all rows; leaves use scalar converters.
        auto visit = [&](ValueView current, std::size_t depth, auto&& self) -> void
        {
            if (depth == Rank)
            {
                data.push_back(current.template as<T>(context));
                return;
            }
            if (!current.value().holds<ArrayValue>())
            {
                // Describe the remaining array levels only on the failure path.
                Type expected = Type::single(detail::KindOf_t<T>{});
                for (std::size_t axis = depth; axis < Rank; ++axis)
                    expected = Type::array(std::move(expected));
                throw detail::ValueError(detail::type_mismatch(
                    current.path(), detail::parameter_type_name(expected), current.value()));
            }
            const auto entries = current.as_array();
            observed.observe(depth, entries.size(), current.path());
            for (auto entry : entries) self(entry, depth + 1, self);
        };
        try
        {
            visit(view, 0, visit);
        }
        catch (const detail::ValueError& error)
        {
            throw detail::ValueError(
                format_error(error) +
                detail::expected_shape(std::vector<std::optional<std::size_t>>(Rank)));
        }
        typename Tensor<T, Rank>::shape_type shape{};
        for (std::size_t dimension = 0; dimension < Rank; ++dimension)
            shape[dimension] =
                dimension < observed.dimensions.size() ? observed.dimensions[dimension].size : 0;
        return Tensor<T, Rank>{shape, std::move(data)};
    }

    /**
     * @brief Serializes tensor data as nested arrays in logical dimension order.
     * @param value Tensor with consistent shape and row-major element storage.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owning nested array Value; leaves use their default converters.
     * @throws Error For shape overflow or a shape/data-count mismatch.
     * Element-converter errors propagate. Empty axes cannot encode deeper extents.
     */
    Value write(const Tensor<T, Rank>& value, const WriteContext& context = {}) const
    {
        if (detail::tensor_element_count(value.shape()) != value.data().size())
            throw Error("Tensor shape does not match its stored element count");
        return detail::tensor_to_nested_values(
            value.shape(), detail::tensor_row_major_strides(value.shape()),
            [&](std::size_t offset) { return to_value(value.data()[offset], context); });
    }
};

/** @brief Converts an ordered sequence, recursively using default or local element conversion. */
template <typename T, typename Allocator>
struct converter<std::vector<T, Allocator>>
{
    using container_type = std::vector<T, Allocator>;

    /** @brief Reads elements with their default converters and per-call context. */
    container_type read(ValueView view, const ReadContext& context) const
        requires detail::ReadableAs<T, converter<T>>
    {
        return read(view, converter<T>{}, context);
    }

    /** @brief Writes elements with their default converters and per-call context. */
    Value write(const container_type& value, const WriteContext& context) const
        requires detail::WritableAs<T, converter<T>>
    {
        return write(value, converter<T>{}, context);
    }

    /**
     * @brief Reads array elements into an owning sequence in input order.
     * @tparam Conversion Element reader, defaulting to converter<T>.
     * @param view Borrowed array with each element convertible to T.
     * @param conversion Borrowed policy for T, or recursively for supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return A new container preserving element order and owning its converted values.
     * @throws Error If input is not an array or an element cannot be converted.
     * The result uses a default-constructed allocator and accepts any array length.
     */
    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {},
                        const ReadContext& context = {}) const
    {
        constexpr bool default_policies = std::is_default_constructible_v<Allocator>;
        static_assert(default_policies,
                      "tiny_schema: vector reader requires default-constructible allocator and "
                      "policy objects");
        // Custom allocators may construct elements without an ordinary move/copy constructor.
        constexpr bool insertable =
            !std::is_same_v<Allocator, std::allocator<typename container_type::value_type>> ||
            std::is_constructible_v<T, T&&>;
        static_assert(insertable,
                      "tiny_schema: vector reader with std::allocator requires elements "
                      "constructible from their converted values");
        if constexpr (default_policies && insertable)
        {
            const auto array = view.as_array();
            container_type result;
            result.reserve(array.size());
            for (auto element : array)
                result.push_back(element.template as<T>(conversion, context));
            return result;
        }
        else
            throw Error("Invalid vector reader construction requirements");
    }

    /**
     * @brief Serializes each element into an owning array in sequence order.
     * @tparam Conversion Element writer, defaulting to converter<T>.
     * @param value Source sequence, borrowed for the call.
     * @param conversion Borrowed policy for T or supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An array Value with one independently converted value per source element.
     * Converter exceptions propagate; no array length or element schema is inferred.
     */
    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {},
                const WriteContext& context = {}) const
    {
        ArrayValue result;
        result.reserve(value.size());
        for (const auto& element : value) result.push_back(to_value(element, conversion, context));
        return Value{std::move(result)};
    }
};

/** @brief Converts a fixed array, checking its extent without requiring default-constructible
 * elements. */
template <typename T, std::size_t N>
struct converter<std::array<T, N>>
{
    using container_type = std::array<T, N>;

    /** @brief Reads elements with their default converters and per-call context. */
    container_type read(ValueView view, const ReadContext& context) const
        requires detail::ReadableAs<T, converter<T>>
    {
        return read(view, converter<T>{}, context);
    }

    /** @brief Writes elements with their default converters and per-call context. */
    Value write(const container_type& value, const WriteContext& context) const
        requires detail::WritableAs<T, converter<T>>
    {
        return write(value, converter<T>{}, context);
    }

    /**
     * @brief Reads array elements into an owning sequence in input order.
     * @tparam Conversion Element reader, defaulting to converter<T>.
     * @param view Borrowed array with each element convertible to T.
     * @param conversion Borrowed policy for T, or recursively for supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return A new container preserving element order and owning its converted values.
     * @throws Error If input is not an array or an element cannot be converted.
     * Exactly N entries are required, otherwise Error is thrown. Elements are constructed
     * directly from conversion results; T need not have a default constructor.
     */
    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {},
                        const ReadContext& context = {}) const
    {
        const auto array = view.as_array();
        if (array.size() != N)
            throw detail::ValueError(detail::array_length_error(view.path(), N, array.size()));
        return [&]<std::size_t... I>(std::index_sequence<I...>)
        {
            return container_type{array[I].template as<T>(conversion, context)...};
        }(std::make_index_sequence<N>{});
    }

    /**
     * @brief Serializes each element into an owning array in sequence order.
     * @tparam Conversion Element writer, defaulting to converter<T>.
     * @param value Source sequence, borrowed for the call.
     * @param conversion Borrowed policy for T or supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An array Value with one independently converted value per source element.
     * Converter exceptions propagate; no array length or element schema is inferred.
     */
    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {},
                const WriteContext& context = {}) const
    {
        ArrayValue result;
        result.reserve(value.size());
        for (const auto& element : value) result.push_back(to_value(element, conversion, context));
        return Value{std::move(result)};
    }
};

/** @brief Converts a string-keyed table; comparator, hash, and allocator state are
 * default-constructed. */
template <typename T, typename Compare, typename Allocator>
struct converter<std::map<std::string, T, Compare, Allocator>>
{
    using container_type = std::map<std::string, T, Compare, Allocator>;

    /** @brief Reads elements with their default converters and per-call context. */
    container_type read(ValueView view, const ReadContext& context) const
        requires detail::ReadableAs<T, converter<T>>
    {
        return read(view, converter<T>{}, context);
    }

    /** @brief Writes elements with their default converters and per-call context. */
    Value write(const container_type& value, const WriteContext& context) const
        requires detail::WritableAs<T, converter<T>>
    {
        return write(value, converter<T>{}, context);
    }

    /**
     * @brief Reads each table entry into an owning string-keyed container.
     * @tparam Conversion Mapped-value reader, defaulting to converter<T>.
     * @param view Borrowed table; keys are copied verbatim and values converted independently.
     * @param conversion Borrowed policy for T, or recursively for supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return A new container with default-constructed policy/allocator state.
     * @throws Error If input is not a table or an entry cannot be converted.
     * Conversion order follows the table's unspecified iteration order; output ordering
     * follows the destination container's policy. No schema is inferred.
     */
    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {},
                        const ReadContext& context = {}) const
    {
        constexpr bool default_policies =
            std::is_default_constructible_v<Allocator> && std::is_default_constructible_v<Compare>;
        static_assert(
            default_policies,
            "tiny_schema: map reader requires default-constructible allocator and policy objects");
        // Custom allocators may construct elements without an ordinary move/copy constructor.
        constexpr bool insertable =
            !std::is_same_v<Allocator, std::allocator<typename container_type::value_type>> ||
            std::is_constructible_v<T, T&&>;
        static_assert(insertable,
                      "tiny_schema: map reader with std::allocator requires elements constructible "
                      "from their converted values");
        if constexpr (default_policies && insertable)
        {
            container_type result;
            for (auto entry : view.as_table())
            {
                // Distinct source keys may compare equivalent under the application's comparator.
                // Reject the collision instead of silently discarding an entry.
                const auto [position, inserted] = result.emplace(
                    std::string{entry.key}, entry.value.template as<T>(conversion, context));
                if (!inserted)
                    throw detail::ValueError(std::string{entry.value.path()} +
                                             ": key collides with " +
                                             detail::quoted_text(position->first) +
                                             " under the destination map's comparison policy.");
            }
            return result;
        }
        else
            throw Error("Invalid map reader construction requirements");
    }

    /**
     * @brief Serializes the mapped values while preserving each string key.
     * @tparam Conversion Mapped-value writer, defaulting to converter<T>.
     * @param value Source container, borrowed for the call.
     * @param conversion Borrowed policy for T or supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owning table Value; the source comparator/hasher is not serialized.
     * Converter exceptions propagate. Field constraints require a separate schema or binding.
     */
    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {},
                const WriteContext& context = {}) const
    {
        TableValue result;
        result.reserve(value.size());
        for (const auto& [key, element] : value)
            result.emplace(key, to_value(element, conversion, context));
        return Value{std::move(result)};
    }
};

/** @brief Converts a string-keyed table; comparator, hash, and allocator state are
 * default-constructed. */
template <typename T, typename Hash, typename Equal, typename Allocator>
struct converter<std::unordered_map<std::string, T, Hash, Equal, Allocator>>
{
    using container_type = std::unordered_map<std::string, T, Hash, Equal, Allocator>;

    /** @brief Reads elements with their default converters and per-call context. */
    container_type read(ValueView view, const ReadContext& context) const
        requires detail::ReadableAs<T, converter<T>>
    {
        return read(view, converter<T>{}, context);
    }

    /** @brief Writes elements with their default converters and per-call context. */
    Value write(const container_type& value, const WriteContext& context) const
        requires detail::WritableAs<T, converter<T>>
    {
        return write(value, converter<T>{}, context);
    }

    /**
     * @brief Reads each table entry into an owning string-keyed container.
     * @tparam Conversion Mapped-value reader, defaulting to converter<T>.
     * @param view Borrowed table; keys are copied verbatim and values converted independently.
     * @param conversion Borrowed policy for T, or recursively for supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return A new container with default-constructed policy/allocator state.
     * @throws Error If input is not a table or an entry cannot be converted.
     * Conversion order follows the table's unspecified iteration order; output ordering
     * follows the destination container's policy. No schema is inferred.
     */
    template <typename Conversion = converter<T>>
        requires detail::ReadableAs<T, Conversion>
    container_type read(ValueView view, const Conversion& conversion = {},
                        const ReadContext& context = {}) const
    {
        constexpr bool default_policies = std::is_default_constructible_v<Allocator> &&
                                          std::is_default_constructible_v<Hash> &&
                                          std::is_default_constructible_v<Equal>;
        static_assert(default_policies,
                      "tiny_schema: unordered_map reader requires default-constructible allocator "
                      "and policy objects");
        // Custom allocators may construct elements without an ordinary move/copy constructor.
        constexpr bool insertable =
            !std::is_same_v<Allocator, std::allocator<typename container_type::value_type>> ||
            std::is_constructible_v<T, T&&>;
        static_assert(insertable,
                      "tiny_schema: unordered_map reader with std::allocator requires elements "
                      "constructible from their converted values");
        if constexpr (default_policies && insertable)
        {
            const auto table = view.as_table();
            container_type result;
            result.reserve(table.size());
            for (auto entry : table)
            {
                // Application-defined equality can merge distinct source keys; losing an entry
                // during conversion must be reported even when the hash/equality policy is valid.
                const auto [position, inserted] = result.emplace(
                    std::string{entry.key}, entry.value.template as<T>(conversion, context));
                if (!inserted)
                    throw detail::ValueError(std::string{entry.value.path()} +
                                             ": key collides with " +
                                             detail::quoted_text(position->first) +
                                             " under the destination map's equality policy.");
            }
            return result;
        }
        else
            throw Error("Invalid unordered_map reader construction requirements");
    }

    /**
     * @brief Serializes the mapped values while preserving each string key.
     * @tparam Conversion Mapped-value writer, defaulting to converter<T>.
     * @param value Source container, borrowed for the call.
     * @param conversion Borrowed policy for T or supported nested elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owning table Value; the source comparator/hasher is not serialized.
     * Converter exceptions propagate. Field constraints require a separate schema or binding.
     */
    template <typename Conversion = converter<T>>
        requires detail::WritableAs<T, Conversion>
    Value write(const container_type& value, const Conversion& conversion = {},
                const WriteContext& context = {}) const
    {
        TableValue result;
        result.reserve(value.size());
        for (const auto& [key, element] : value)
            result.emplace(key, to_value(element, conversion, context));
        return Value{std::move(result)};
    }
};

}  // namespace tiny_schema
