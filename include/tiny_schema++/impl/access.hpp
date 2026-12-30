// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Owning tensors and scalar range checks shared by validation and converters.
 */
#include "field.hpp"
#include "diagnostics.hpp"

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
            throw ValueError(value_location(name) + ": " + scalar_to_string(value) +
                             " is outside the range of the requested floating-point type.");
        }
        return static_cast<T>(source);
    }
    else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, std::int64_t> &&
                       !std::is_same_v<T, bool>)
    {
        const auto source = read_scalar<std::int64_t>(value, name);
        if (!integral_in_range<T>(source))
        {
            throw ValueError(value_location(name) + ": " + scalar_to_string(value) +
                             " is outside the range of the requested integer type.");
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

    throw ValueError(value_location(name) + ": expected " +
                     parameter_type_name(Type::single(KindOf_t<T>{})) + ", got " +
                     scalar_description(value) + ".");
}

}  // namespace detail

/**
 * @brief Owning, row-major access to a rectangular nested scalar array.
 * @tparam T Stored element type; the default reader supports arithmetic types and std::string.
 * @tparam Rank Number of dimensions, strictly greater than zero.
 * Obtain from config.get<Tensor<double, 2>>("matrix") or construct from shape/data.
 * The last dimension varies fastest in the flat data() representation.
 */
template <typename T, std::size_t Rank>
class Tensor
{
    static_assert(Rank > 0, "A tensor must have at least one dimension");

   public:
    using shape_type = std::array<std::size_t, Rank>;

    /**
     * @brief Takes ownership of a shape and its flat row-major element sequence.
     * @param shape Length along each dimension, outermost first; zero permits an empty tensor.
     * @param values Flat elements; callers must supply the product of shape's extents.
     * This constructor stores the inputs without validating their consistency.
     * The default converter checks shape/data consistency when serializing.
     * @code
     * Tensor<double, 2> matrix({2, 3}, {1, 2, 3, 4, 5, 6});
     * auto entry = matrix(1, 2); // 6.0
     * @endcode
     */
    constexpr Tensor(shape_type shape, std::vector<T> values)
        : shape_(std::move(shape)), values_(std::move(values))
    {
    }

    /**
     * @brief Borrows the lengths of all dimensions, outermost first.
     * @return A reference to this tensor's shape; do not retain it past the tensor's lifetime.
     * Example: matrix.shape()[1] is the column count of a rank-two tensor.
     */
    constexpr const shape_type& shape() const
    {
        return shape_;
    }

    /**
     * @brief Borrows the contiguous logical sequence in row-major order.
     * @return A const vector reference, valid while this tensor's storage is unchanged.
     * Useful for passing flattened data to application containers; copy it to retain
     * ownership independently. std::vector<bool> retains its usual packed representation.
     */
    constexpr const std::vector<T>& data() const
    {
        return values_;
    }

    /**
     * @brief Reads one element using checked multidimensional coordinates.
     * @tparam Indices Integral argument types; exactly Rank arguments are required.
     * @param indices Zero-based coordinates, outermost dimension first.
     * @return The element by value, not a mutable reference.
     * @throws Error For a negative coordinate, a coordinate outside its dimension, or a
     *               flattened offset overflow.
     * @throws std::out_of_range If manually supplied storage is shorter than the computed offset.
     */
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
            if (offset > (std::numeric_limits<std::size_t>::max() - coordinates[dimension]) /
                             shape_[dimension])
                throw Error("Tensor index offset overflows size_t");
            offset = offset * shape_[dimension] + coordinates[dimension];
        }
        return values_.at(offset);
    }

   private:
    /** @internal @brief Rejects negative coordinates before unsigned offset arithmetic. */
    template <typename Index>
    static constexpr std::size_t checked_index(Index index)
    {
        if constexpr (std::is_signed_v<Index>)
        {
            if (index < 0)
                throw Error("Tensor indices cannot be negative");
        }
        if (!detail::integral_in_range<std::size_t>(index))
            throw Error("Tensor index is out of bounds");
        return static_cast<std::size_t>(index);
    }

    shape_type shape_;
    std::vector<T> values_;
};

}  // namespace tiny_schema
