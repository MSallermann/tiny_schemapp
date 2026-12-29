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

template <typename T>
concept ConvertibleToConfig = requires(const T& value) {
    { value.to_config() } -> std::same_as<Config>;
};

/**
 * @brief Default conversion customization point, declared early for value builders.
 *
 * Specialize with const read(ValueView) -> T and write(const T&) -> Value.
 * The contract and local callback adapter are documented in value_converters.hpp;
 * supplied implementations are in default_value_converters.hpp.
 */
template <typename T, typename Enable = void>
struct converter;

/**
 * @brief Serializes through converter<T>, returning an owned schema Value.
 *
 * Table and array builders use this same customization point recursively.
 * Conversion does not itself infer a schema; validation depends on the converter
 * (for example, a domain to_config() may validate). Exceptions propagate.
 */
template <typename T>
Value to_value(const T& value)
{
    return converter<T>{}.write(value);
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

// Read scalars through logical indices without assuming a storage layout.
template <std::size_t Rank, typename Getter>
    requires std::invocable<Getter&, const std::array<std::size_t, Rank>&>
Value make_tensor(const std::array<std::size_t, Rank>& shape, Getter&& getter)
{
    detail::tensor_element_count(shape);
    return detail::tensor_to_nested_values(
        shape, [&](const auto& indices) { return to_value(std::invoke(getter, indices)); });
}

// Strides are nonnegative element offsets, not byte offsets. Zero strides allow broadcasting.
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

// Without explicit strides, interpret the buffer in contiguous row-major order.
template <typename T, std::size_t Extent, std::size_t Rank>
Value make_tensor(std::span<T, Extent> buffer, const std::array<std::size_t, Rank>& shape)
{
    return make_tensor(buffer, shape, detail::tensor_row_major_strides(shape));
}

struct TableEntry
{
    std::string key;
    Value value;

    template <typename T>
    TableEntry(std::string key, T&& value)
        : key(std::move(key)), value(to_value(std::forward<T>(value)))
    {
    }
};

inline TableValue make_table(std::initializer_list<TableEntry> entries)
{
    TableValue result;
    result.reserve(entries.size());
    for (const auto& entry : entries) result.emplace(entry.key, entry.value);
    return result;
}

inline Value make_table_value(std::initializer_list<TableEntry> entries)
{
    return Value{make_table(entries)};
}

template <typename Getter>
    requires std::invocable<Getter&, std::size_t>
Value make_array(std::size_t size, Getter&& getter)
{
    ArrayValue values;
    values.reserve(size);
    for (std::size_t index = 0; index < size; ++index)
        values.push_back(to_value(std::invoke(getter, std::size_t{index})));
    return Value{std::move(values)};
}

}  // namespace tiny_schema
