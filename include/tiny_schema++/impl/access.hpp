// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

// Typed value access and rectangular tensor helpers.
#include "field.hpp"

namespace tiny_schema
{
template <typename T>
T get_single_as(const Scalar& value, std::string_view name)
{
    if constexpr (std::is_floating_point_v<T> && !std::is_same_v<T, double>)
    {
        const double source = get_single_as<double>(value, name);
        if (source < std::numeric_limits<T>::lowest() || source > std::numeric_limits<T>::max())
        {
            throw Error("Value for '" + std::string{name} +
                                     "' is outside the range of the requested floating-point type.");
        }
        return static_cast<T>(source);
    }
    else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, std::int64_t> &&
                       !std::is_same_v<T, bool>)
    {
        const auto source = get_single_as<std::int64_t>(value, name);
        if (!std::in_range<T>(source))
        {
            throw Error("Value for '" + std::string{name} +
                                     "' is outside the range of the requested integral type.");
        }
        return static_cast<T>(source);
    }
    else if constexpr (std::is_same_v<T, const char*>)
    {
        static_assert(!std::is_same_v<T, const char*>, "Use std::string, not const char*");
    }
    else if (std::holds_alternative<T>(value))
    {
        return std::get<T>(value);
    }

    throw Error("Tried to use '" + std::string{name} +
                             "' as an incompatible scalar type.");
}

template <typename T>
T get_single(const Value& value, std::string_view name)
{
    if (!value.holds<Scalar>())
    {
        throw Error("Tried to use '" + std::string{name} +
                                 "' as a scalar, but it is not scalar.");
    }

    return get_single_as<T>(value.get<Scalar>(), name);
}

template <typename T>
std::vector<T> get_array(const Value& value, std::string_view name)
{
    if (!value.holds<ArrayValue>())
    {
        throw Error("Tried to use '" + std::string{name} +
                                 "' as an array, but it is not an array.");
    }

    const auto& arr = value.get<ArrayValue>();

    std::vector<T> out;
    out.reserve(arr.size());

    for (std::size_t i = 0; i < arr.size(); ++i)
    {
        out.push_back(get_single<T>(arr[i], std::string{name} + "[" + std::to_string(i) + "]"));
    }

    return out;
}

template <typename T>
void append_flat_array(const Value& value, std::string_view path, std::vector<T>& output)
{
    if (value.holds<ArrayValue>())
    {
        const auto& entries = value.get<ArrayValue>();
        for (std::size_t i = 0; i < entries.size(); ++i)
            append_flat_array(entries[i],
                              std::string{path} + "[" + std::to_string(i) + "]",
                              output);
        return;
    }

    output.push_back(get_single<T>(value, path));
}

/** @brief Read an array whose entries are scalar arrays. */
template <typename T>
std::vector<std::vector<T>> get_nested_array(const Value& value, std::string_view name)
{
    if (!value.holds<ArrayValue>())
        throw Error("Expected an array at '" + std::string{name} + "'");

    const auto& outer = value.get<ArrayValue>();
    std::vector<std::vector<T>> result;
    result.reserve(outer.size());
    for (std::size_t index = 0; index < outer.size(); ++index)
    {
        const auto row_name =
            std::string{name} + "[" + std::to_string(index) + "]";
        result.push_back(get_array<T>(outer[index], row_name));
    }
    return result;
}

/** @brief Flatten a validated nested scalar array in row-major order. */
// Fixed extents should normally be declared with Field::Tensor so shape validation remains part
// of the schema.
template <typename T>
std::vector<T> get_flat_array(const Value& value, std::string_view name)
{
    std::vector<T> output;
    append_flat_array(value, name, output);
    return output;
}

/** @brief Owning, row-major access to a rectangular nested scalar array. */
template <typename T, std::size_t Rank>
class Tensor
{
    static_assert(Rank > 0, "A tensor must have at least one dimension");

public:
    using shape_type = std::array<std::size_t, Rank>;

    Tensor(shape_type shape, std::vector<T> values)
        : shape_(std::move(shape)), values_(std::move(values))
    {
    }

    const shape_type& shape() const { return shape_; }

    const std::vector<T>& data() const { return values_; }

    template <typename... Indices>
        requires(sizeof...(Indices) == Rank &&
                 (std::is_integral_v<std::remove_cvref_t<Indices>> && ...))
    T operator()(Indices... indices) const
    {
        const std::array<std::size_t, Rank> coordinates{checked_index(indices)...};
        std::size_t offset = 0;
        for (std::size_t dimension = 0; dimension < Rank; ++dimension)
        {
            if (coordinates[dimension] >= shape_[dimension])
                throw Error("Tensor index is out of bounds");
            offset = offset * shape_[dimension] + coordinates[dimension];
        }
        return values_.at(offset);
    }

private:
    template <typename Index>
    static std::size_t checked_index(Index index)
    {
        if constexpr (std::is_signed_v<Index>)
        {
            if (index < 0) throw Error("Tensor indices cannot be negative");
        }
        return static_cast<std::size_t>(index);
    }

    shape_type shape_;
    std::vector<T> values_;
};

/** @brief Read a rectangular nested scalar array as an owning row-major tensor. */
template <typename T, std::size_t Rank>
Tensor<T, Rank> get_tensor(const Value& value, std::string_view name)
{
    static_assert(Rank > 0, "A tensor must have at least one dimension");

    using shape_type = typename Tensor<T, Rank>::shape_type;
    std::array<std::optional<std::size_t>, Rank> dimensions{};
    std::vector<T> data;

    auto visit = [&](const Value& current,
                     std::size_t depth,
                     const std::string& path,
                     auto&& self) -> void {
        if (depth == Rank)
        {
            if (current.holds<ArrayValue>())
                throw Error("Expected a scalar at '" + path + "'");
            data.push_back(get_single<T>(current, path));
            return;
        }

        if (!current.holds<ArrayValue>())
        {
            throw Error("Expected an array at '" + path + "' while reading a " +
                        std::to_string(Rank) + "D tensor");
        }

        const auto& entries = current.get<ArrayValue>();
        if (!dimensions[depth].has_value())
            dimensions[depth] = entries.size();
        else if (*dimensions[depth] != entries.size())
            throw Error("Tensor dimension " + std::to_string(depth) + " at '" + path +
                        "' is not rectangular");

        for (std::size_t index = 0; index < entries.size(); ++index)
        {
            self(entries[index],
                 depth + 1,
                 path + "[" + std::to_string(index) + "]",
                 self);
        }
    };

    visit(value, 0, std::string{name}, visit);

    shape_type shape{};
    for (std::size_t dimension = 0; dimension < Rank; ++dimension)
        shape[dimension] = dimensions[dimension].value_or(0);

    return Tensor<T, Rank>{shape, std::move(data)};
}

}  // namespace tiny_schema
