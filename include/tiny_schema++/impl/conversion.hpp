// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

// Conversion from ordinary C++ containers into schema values.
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

inline Value to_value(const Value& value)
{
    return value;
}
inline Value to_value(const Scalar& value)
{
    return Value{value};
}
inline Value to_value(const TableValue& values)
{
    return Value{values};
}
inline Value to_value(const Config& value);
inline Value to_value(const char* value)
{
    return Value{Scalar{std::string{value}}};
}
inline Value to_value(std::string_view value)
{
    return Value{Scalar{std::string{value}}};
}
inline Value to_value(const std::string& value)
{
    return Value{Scalar{value}};
}
inline Value to_value(bool value)
{
    return Value{Scalar{value}};
}
inline Value to_value(double value)
{
    return Value{Scalar{value}};
}
inline Value to_value(float value)
{
    return Value{Scalar{static_cast<double>(value)}};
}

template <typename T>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
Value to_value(T value)
{
    if (!std::in_range<std::int64_t>(value))
        throw Error("Integral value is outside tiny_schema's supported signed 64-bit range");
    return Value{Scalar{static_cast<std::int64_t>(value)}};
}

template <ConvertibleToConfig T>
Value to_value(const T& value)
{
    return to_value(value.to_config());
}

// Declare every container overload before defining them so recursive conversion works for
// mixed nesting too, such as a vector of maps or an array of vectors.
template <typename T>
Value to_value(const std::vector<T>& values);

template <typename T, std::size_t N>
Value to_value(const std::array<T, N>& values);

template <typename T, std::size_t Extent>
Value to_value(std::span<T, Extent> values);

template <typename T, std::size_t Rank>
Value to_value(const Tensor<T, Rank>& tensor);

template <typename T, typename Compare, typename Allocator>
Value to_value(const std::map<std::string, T, Compare, Allocator>& values);

template <typename T, typename Hash, typename Equal, typename Allocator>
Value to_value(const std::unordered_map<std::string, T, Hash, Equal, Allocator>& values);

template <typename T>
Value to_value(const std::vector<T>& values)
{
    ArrayValue result;
    result.reserve(values.size());
    for (const auto& value : values) result.push_back(to_value(value));
    return Value{std::move(result)};
}

template <typename T, std::size_t N>
Value to_value(const std::array<T, N>& values)
{
    ArrayValue result;
    result.reserve(N);
    for (const auto& value : values) result.push_back(to_value(value));
    return Value{std::move(result)};
}

template <typename T, std::size_t Extent>
Value to_value(std::span<T, Extent> values)
{
    ArrayValue result;
    result.reserve(values.size());
    for (const auto& value : values) result.push_back(to_value(value));
    return Value{std::move(result)};
}

template <typename T, typename Compare, typename Allocator>
Value to_value(const std::map<std::string, T, Compare, Allocator>& values)
{
    TableValue result;
    result.reserve(values.size());
    for (const auto& [key, value] : values) result.emplace(key, to_value(value));
    return Value{std::move(result)};
}

template <typename T, typename Hash, typename Equal, typename Allocator>
Value to_value(const std::unordered_map<std::string, T, Hash, Equal, Allocator>& values)
{
    TableValue result;
    result.reserve(values.size());
    for (const auto& [key, value] : values) result.emplace(key, to_value(value));
    return Value{std::move(result)};
}

namespace detail
{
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

template <typename T, std::size_t Rank>
Value to_value(const Tensor<T, Rank>& tensor)
{
    if (detail::tensor_element_count(tensor.shape()) != tensor.data().size())
        throw Error("Tensor shape does not match its stored element count");
    return detail::tensor_to_nested_values(
        tensor.shape(), detail::tensor_row_major_strides(tensor.shape()),
        [&](std::size_t offset) { return to_value(tensor.data()[offset]); });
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

template <typename T>
Value make_array(const std::vector<T>& values)
{
    return to_value(values);
}

template <typename T, std::size_t N>
Value make_array(const std::array<T, N>& values)
{
    return to_value(values);
}

template <typename T, std::size_t Extent>
Value make_array(std::span<T, Extent> values)
{
    return to_value(values);
}

// we need this forward declaration to be able to create
// a map schema before knowing the full type
inline std::shared_ptr<Schema> make_open_table_schema(const Type& value_type)
{
    auto res = std::make_shared<Schema>();
    res->allow_extra_entries = true;
    res->extra_entry_type = value_type;
    return res;
}

inline std::shared_ptr<Schema> make_open_table_schema(const Field& entry_field)
{
    if (!entry_field.m_unnamed)
        throw Error("A map entry field must be created with `no_name` as its name");

    auto res = std::make_shared<Schema>();
    res->allow_extra_entries = true;
    res->extra_entry_field = entry_field;
    return res;
}

inline std::string as_comma_separated_list(std::vector<std::string> values)
{
    std::sort(values.begin(), values.end());
    std::string res;

    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (i != 0)
            res += ", ";
        res += values[i];
    }

    return res;
}

inline std::string scalar_to_string(const Scalar& scalar)
{
    return std::visit(
        [](const auto& value) -> std::string
        {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, std::string>)
                return "'" + value + "'";
            else if constexpr (std::is_same_v<T, bool>)
                return value ? "true" : "false";
            else
                return std::to_string(value);
        },
        scalar);
}

inline std::vector<std::string> sorted_names(const std::unordered_set<std::string>& names)
{
    std::vector<std::string> result{names.begin(), names.end()};
    std::sort(result.begin(), result.end());
    return result;
}

inline std::vector<std::string> sorted_names(
    const std::unordered_map<std::string, std::shared_ptr<Schema>>& values)
{
    std::vector<std::string> names;
    names.reserve(values.size());
    for (const auto& [name, value] : values) names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

}  // namespace tiny_schema
