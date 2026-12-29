// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Owning tensors and scalar range checks shared by validation and converters.
 */
#include "field.hpp"

namespace tiny_schema
{
namespace detail
{
/**
 * @internal
 * @brief Reads an exact scalar kind and checks the destination numeric range.
 *
 * Shared by field-bound validation and scalar converters so both use identical
 * narrowing rules. Integers and floating-point values are distinct scalar kinds.
 */
template <typename T>
T read_scalar(const Scalar& value, std::string_view name)
{
    if constexpr (std::is_floating_point_v<T> && !std::is_same_v<T, double>)
    {
        const double source = read_scalar<double>(value, name);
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
        const auto source = read_scalar<std::int64_t>(value, name);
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

    throw Error("Tried to use '" + std::string{name} + "' as an incompatible scalar type.");
}

}  // namespace detail

/** @brief Owning, row-major access to a rectangular nested scalar array. */
template <typename T, std::size_t Rank>
class Tensor
{
    static_assert(Rank > 0, "A tensor must have at least one dimension");

   public:
    using shape_type = std::array<std::size_t, Rank>;

    constexpr Tensor(shape_type shape, std::vector<T> values)
        : shape_(std::move(shape)), values_(std::move(values))
    {
    }

    constexpr const shape_type& shape() const
    {
        return shape_;
    }

    constexpr const std::vector<T>& data() const
    {
        return values_;
    }

    template <typename... Indices>
        requires(sizeof...(Indices) == Rank &&
                 (std::is_integral_v<std::remove_cvref_t<Indices>> && ...))
    constexpr T operator()(Indices... indices) const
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
    static constexpr std::size_t checked_index(Index index)
    {
        if constexpr (std::is_signed_v<Index>)
        {
            if (index < 0)
                throw Error("Tensor indices cannot be negative");
        }
        return static_cast<std::size_t>(index);
    }

    shape_type shape_;
    std::vector<T> values_;
};

}  // namespace tiny_schema
