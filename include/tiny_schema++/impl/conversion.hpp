// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Value serialization entry points and builders for tables, arrays, and tensors.
 */
#include "schema_definition.hpp"
#include <functional>
#include <span>

namespace tiny_schema
{
// Convert ordinary C++ values into the format-independent representation used by the schema
// layer. Keeping this conversion here lets domain serializers build tables without repeating
// Scalar/ArrayValue plumbing for every field.
struct Config;

/**
 * @brief Default conversion customization point, declared early for value builders.
 * @tparam T Application type whose schema-value representation is being defined.
 * @tparam Enable Optional specialization selector; normally left as void.
 *
 * Specialize with const read(ValueView) -> T and write(const T&) -> Value.
 * The contract and local callback adapter are documented in value_converters.hpp;
 * supplied implementations are in default_value_converters.hpp.
 */
template <typename T, typename Enable = void>
struct converter;

/**
 * @brief Serializes through converter<T>, returning an owned schema Value.
 * @tparam T Source type, inferred from value.
 * @param value Source object, borrowed during conversion.
 * @return An independent scalar, array, or table as defined by converter<T>::write().
 *
 * Table and array builders use this same customization point recursively.
 * Conversion does not itself infer a schema; validation depends on the converter
 * (for example, a domain to_config() may validate). Exceptions propagate.
 * @code
 * auto values = to_value(std::vector<double>{1.0, 2.0});
 * auto text = to_value("output.dat"); // Copies the string into owned storage.
 * @endcode
 * @see make_converter, to_value(const T&, const Converter&)
 */
template <typename T>
Value to_value(const T& value)
{
    if constexpr (requires {
                      { converter<T>{}.write(value) } -> std::same_as<Value>;
                  })
        return converter<T>{}.write(value);
    else
    {
        static_assert(detail::always_false_v<T>,
                      "tiny_schema: no default value writer returning Value for this type. Define "
                      "converter<T>::write(const T&) const -> Value or pass an explicit converter "
                      "(nested records use field(declaration, "
                      "member(pointer).convert_with(nested_binding))).");
        return Value{Null{}};
    }
}

namespace detail
{
/**
 * @internal
 * @brief Computes the number of tensor leaves with overflow checks.
 * Empty tensors have zero leaves regardless of the other extents.
 */
template <std::size_t Rank>
constexpr std::size_t tensor_element_count(const std::array<std::size_t, Rank>& shape)
{
    static_assert(Rank > 0, "A tensor must have at least one dimension");
    if (std::find(shape.begin(), shape.end(), 0) != shape.end())
        return 0;
    std::size_t count = 1;
    for (const auto extent : shape)
    {
        if (extent > std::numeric_limits<std::size_t>::max() / count)
            throw Error("Tensor element count overflows size_t");
        count *= extent;
    }
    return count;
}

/** @internal @brief Computes contiguous element strides after checking shape overflow. */
template <std::size_t Rank>
constexpr std::array<std::size_t, Rank> tensor_row_major_strides(
    const std::array<std::size_t, Rank>& shape)
{
    std::array<std::size_t, Rank> strides{};
    // Also checks multiplication before computing the strides.
    if (tensor_element_count(shape) == 0)
        return strides;
    std::size_t stride = 1;
    for (std::size_t dimension = Rank; dimension-- > 0;)
    {
        strides[dimension] = stride;
        stride *= shape[dimension];
    }
    return strides;
}

/**
 * @internal
 * @brief Builds nested arrays, asking read for each leaf by its logical coordinates.
 * The caller checks the shape and returns an owned Value from read.
 */
template <std::size_t Rank, typename Read>
Value tensor_to_nested_values(const std::array<std::size_t, Rank>& shape, Read&& read)
{
    std::array<std::size_t, Rank> indices{};
    auto visit = [&](std::size_t dimension, auto&& self) -> Value
    {
        if (dimension == Rank)
            return std::invoke(read, std::as_const(indices));
        ArrayValue values;
        values.reserve(shape[dimension]);
        for (std::size_t index = 0; index < shape[dimension]; ++index)
        {
            indices[dimension] = index;
            values.push_back(self(dimension + 1, self));
        }
        return Value{std::move(values)};
    };
    return visit(0, visit);
}

/**
 * @internal
 * @brief Maps logical coordinates to element offsets for a strided leaf reader.
 * The caller checks that the shape and strides stay within its backing storage.
 */
template <std::size_t Rank, typename Read>
Value tensor_to_nested_values(const std::array<std::size_t, Rank>& shape,
                              const std::array<std::size_t, Rank>& strides, Read&& read)
{
    return tensor_to_nested_values(shape,
                                   [&](const auto& indices)
                                   {
                                       std::size_t offset = 0;
                                       for (std::size_t dimension = 0; dimension < Rank;
                                            ++dimension)
                                           offset += indices[dimension] * strides[dimension];
                                       return std::invoke(read, offset);
                                   });
}
}  // namespace detail

/**
 * @brief Builds nested array values by reading logical tensor coordinates.
 * @tparam Rank Positive number of dimensions, inferred from shape.
 * @tparam Getter Callable type, inferred from getter; invoked synchronously, not stored.
 * @param shape Length along each dimension, outermost first.
 * @param getter Callable accepting const std::array<std::size_t, Rank>& and returning
 *               an element supported by to_value(). Called once per coordinate,
 *               with the last dimension varying fastest; never called for empty tensors.
 * @return Owning nested array Value independent of the source's physical layout.
 * @throws Error If the shape's element count overflows size_t. Getter/converter
 *               exceptions propagate unchanged.
 * @code
 * auto matrix = make_tensor(std::array<std::size_t, 2>{2, 3},
 *     [](const auto& ij) { return double(10 * ij[0] + ij[1]); });
 * @endcode
 */
template <std::size_t Rank, typename Getter>
    requires std::invocable<Getter&, const std::array<std::size_t, Rank>&>
Value make_tensor(const std::array<std::size_t, Rank>& shape, Getter&& getter)
{
    using Element =
        std::remove_cvref_t<std::invoke_result_t<Getter&, const std::array<std::size_t, Rank>&>>;
    constexpr bool writable = requires(const Element& value) {
        { converter<Element>{}.write(value) } -> std::same_as<Value>;
    };
    static_assert(writable, "tiny_schema: make_tensor() getter must return a serializable value");
    if constexpr (writable)
    {
        detail::tensor_element_count(shape);
        return detail::tensor_to_nested_values(
            shape, [&](const auto& indices) { return to_value(std::invoke(getter, indices)); });
    }
    else
        return Value{Null{}};
}

/**
 * @brief Copies a strided tensor buffer into owned nested arrays.
 * @tparam T Buffer element type, inferred from buffer; converted through to_value().
 * @tparam Extent Span extent, inferred from buffer.
 * @tparam Rank Positive dimension count, inferred from shape and strides.
 * @param buffer Borrowed backing storage, needed only during this call.
 * @param shape Outer-to-inner dimension lengths.
 * @param strides Nonnegative offsets in elements, not bytes, for advancing each
 *                coordinate. Zero strides repeat a value along that dimension.
 * @return An owning array Value with the requested logical shape.
 * @throws Error For shape/offset overflow or any reachable offset beyond buffer.
 * Extra buffer elements are ignored. Empty tensors never access the buffer.
 * Converter exceptions propagate; schemas are not inferred or applied here.
 * @code
 * double columns[] = {1, 4, 2, 5, 3, 6};
 * auto matrix = make_tensor(std::span{columns},
 *     std::array<std::size_t, 2>{2, 3}, std::array<std::size_t, 2>{1, 2});
 * @endcode
 */
template <typename T, std::size_t Extent, std::size_t Rank>
Value make_tensor(std::span<T, Extent> buffer, const std::array<std::size_t, Rank>& shape,
                  const std::array<std::size_t, Rank>& strides)
{
    auto effective_strides = strides;
    if (detail::tensor_element_count(shape) == 0)
    {
        // Empty tensors never access the buffer or need stride arithmetic.
        effective_strides.fill(0);
    }
    else
    {
        std::size_t maximum_offset = 0;
        for (std::size_t dimension = 0; dimension < Rank; ++dimension)
        {
            if (strides[dimension] != 0 &&
                shape[dimension] - 1 >
                    (std::numeric_limits<std::size_t>::max() - maximum_offset) / strides[dimension])
                throw Error("Tensor stride offset overflows size_t");
            maximum_offset += (shape[dimension] - 1) * strides[dimension];
        }
        if (maximum_offset >= buffer.size())
            throw Error("Tensor shape and strides exceed the buffer bounds");
    }
    return detail::tensor_to_nested_values(
        shape, effective_strides, [&](std::size_t offset) { return to_value(buffer[offset]); });
}

/**
 * @brief Copies a contiguous row-major tensor buffer into nested arrays.
 * @tparam T Buffer element type, inferred from buffer.
 * @tparam Extent Span extent, inferred from buffer.
 * @tparam Rank Positive number of dimensions, inferred from shape.
 * @param buffer Backing storage with at least the product of shape's extents.
 * @param shape Outer-to-inner lengths; the last dimension varies fastest.
 * @return An independent array Value. Trailing buffer elements are ignored.
 * @throws Error For shape overflow or insufficient storage. Conversion errors propagate.
 * For column-major, sliced, or broadcast input, supply explicit element strides.
 */
template <typename T, std::size_t Extent, std::size_t Rank>
Value make_tensor(std::span<T, Extent> buffer, const std::array<std::size_t, Rank>& shape)
{
    return make_tensor(buffer, shape, detail::tensor_row_major_strides(shape));
}

/** @brief One named C++ value converted eagerly for make_table()/make_table_value(). */
struct TableEntry
{
    std::string key;
    Value value;

    /**
     * @brief Stores a key and serializes its value using the default converter.
     * @tparam T Source type, inferred from value.
     * @param key Literal table key, copied/moved into this entry.
     * @param value Source value converted immediately with to_value().
     * To use a local converter, pass to_value(object, conversion) as value.
     * Conversion exceptions propagate; no field schema is applied here.
     */
    template <typename T>
    TableEntry(std::string key, T&& value)
        : key(std::move(key)), value(to_value(std::forward<T>(value)))
    {
    }
};

/**
 * @brief Builds an owning table from named C++ values.
 * @param entries Key/value pairs; TableEntry converts each value through to_value().
 * @return An unordered TableValue with independent value storage. The first entry
 *         wins when a key is repeated; no duplicate-name error is raised here.
 * No schema is applied. Pass the result to Config for normalization and validation.
 * @code
 * auto raw = make_table({{"steps", 10}, {"weights", std::vector<double>{0.2, 0.8}}});
 * @endcode
 */
inline TableValue make_table(std::initializer_list<TableEntry> entries)
{
    TableValue result;
    result.reserve(entries.size());
    for (const auto& entry : entries) result.emplace(entry.key, entry.value);
    return result;
}

/**
 * @brief Builds a table and wraps it as an owning Value.
 * @param entries Named values with make_table()'s conversion and duplicate-key rules.
 * @return A table Value, suitable for nested values, defaults, or converter writers.
 * Use make_table_value({}) for an empty table default; no schema is applied here.
 */
inline Value make_table_value(std::initializer_list<TableEntry> entries)
{
    return Value{make_table(entries)};
}

/**
 * @brief Builds an owning array from indexed application storage.
 * @tparam Getter Callable type, inferred from getter; it is not retained.
 * @param size Number of output elements; zero produces an empty array.
 * @param getter Called once for each index [0, size), in increasing order.
 *               Its result is serialized with to_value().
 * @return An owning array Value, without applying a schema.
 * Getter and conversion exceptions propagate unchanged. Use this builder for
 * custom containers that expose indexed access without a container converter.
 * @code
 * auto squares = make_array(3, [](std::size_t i) { return int(i * i); });
 * @endcode
 */
template <typename Getter>
    requires std::invocable<Getter&, std::size_t>
Value make_array(std::size_t size, Getter&& getter)
{
    using Element = std::remove_cvref_t<std::invoke_result_t<Getter&, std::size_t>>;
    constexpr bool writable = requires(const Element& value) {
        { converter<Element>{}.write(value) } -> std::same_as<Value>;
    };
    static_assert(writable, "tiny_schema: make_array() getter must return a serializable value");
    if constexpr (writable)
    {
        ArrayValue values;
        values.reserve(size);
        for (std::size_t index = 0; index < size; ++index)
            values.push_back(to_value(std::invoke(getter, std::size_t{index})));
        return Value{std::move(values)};
    }
    else
        return Value{Null{}};
}

}  // namespace tiny_schema
