// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Scalar and array constraint checks used by the single value-normalization traversal.
 */
#include "access.hpp"
#include "diagnostics.hpp"

namespace tiny_schema::detail
{
/**
 * @internal
 * @brief Borrows the scalar constraints inherited from enclosing array fields.
 * Links live on the traversal's call stack. Length constraints apply only at the
 * declaring array, while bounds and allowed values also apply to scalar leaves.
 */
struct FieldConstraints
{
    const Field* field;
    const FieldConstraints* parent;
};

/** @internal @brief Tracks defaults being expanded along the current value branch. */
struct DefaultExpansion
{
    const Field* field;
    const DefaultExpansion* parent;
    const Schema* definitions = nullptr;

    bool contains(const Field& candidate, const Schema* scope) const
    {
        for (auto active = this; active; active = active->parent)
            if (active->field == &candidate && active->definitions == scope)
                return true;
        return false;
    }
};

/** @internal @brief Reference scope and default expansion state for a value traversal. */
struct NormalizationContext
{
    const Schema* self_schema = nullptr;
    const DefaultExpansion* defaults = nullptr;
    const Schema* definitions = nullptr;
};

/**
 * @internal
 * @brief Checks shape and constraints while producing owned, normalized values.
 * Defined after Schema. Normalize=false checks default shapes and scalar
 * constraints without allocating output values or running table validators.
 * Failed input branches return placeholders; the shared report prevents those
 * partial values from reaching table validators or escaping Config construction.
 */
template <bool Normalize = true>
inline std::conditional_t<Normalize, Value, void> normalize_value(
    const Value& value, const Type& type, std::string_view path, ValidationErrors& errors,
    const Field* field = nullptr, const FieldConstraints* inherited = nullptr,
    ArrayShape* shape = nullptr, std::size_t depth = 0, NormalizationContext context = {});

/** @internal @brief Checks one scalar's declared kind and rejects non-finite floating values. */
inline void validate_scalar(const SingleParameterKind& expected, const Scalar& scalar,
                            std::string_view path)
{
    const auto actual = raw_single_to_kind(scalar);
    if (!is_same_kind(expected, actual))
        throw ValueError(value_location(path) + ": expected " +
                         parameter_type_name(Type::single(expected)) + ", got " +
                         scalar_description(scalar) + ".");
    if (const auto* x = std::get_if<double>(&scalar))
    {
        static_assert(std::numeric_limits<double>::is_iec559 &&
                      sizeof(double) == sizeof(std::uint64_t));
        // Bit inspection remains reliable when callers compile with -ffast-math.
        if ((std::bit_cast<std::uint64_t>(*x) & UINT64_C(0x7ff0000000000000)) ==
            UINT64_C(0x7ff0000000000000))
            throw ValueError(value_location(path) +
                             ": expected a finite floating-point number, got " +
                             scalar_to_string(scalar) + ".");
    }
}

/** @internal @brief Compares an integer and a double without rounding the integer or overflowing.
 */
inline std::partial_ordering compare_integer_float(std::int64_t integer, double real)
{
    const auto bits = std::bit_cast<std::uint64_t>(real);
    if ((bits & UINT64_C(0x7ff0000000000000)) == UINT64_C(0x7ff0000000000000) &&
        (bits & UINT64_C(0x000fffffffffffff)) != 0)
        return std::partial_ordering::unordered;
    if (real >= 0x1p63)
        return std::partial_ordering::less;
    if (real < -0x1p63)
        return std::partial_ordering::greater;
    const auto truncated = static_cast<std::int64_t>(real);
    if (integer != truncated)
        return integer <=> truncated;
    return static_cast<double>(integer) <=> real;
}

inline std::partial_ordering compare_numbers(const Scalar& left, const Scalar& right)
{
    return std::visit(
        [](const auto& a, const auto& b) -> std::partial_ordering
        {
            using A = std::decay_t<decltype(a)>;
            using B = std::decay_t<decltype(b)>;
            constexpr bool a_number = std::same_as<A, double> || std::same_as<A, std::int64_t>;
            constexpr bool b_number = std::same_as<B, double> || std::same_as<B, std::int64_t>;
            if constexpr (!a_number || !b_number)
                return std::partial_ordering::unordered;
            else if constexpr (std::same_as<A, B>)
                return a <=> b;
            else if constexpr (std::same_as<A, std::int64_t>)
                return compare_integer_float(a, b);
            else
                return 0 <=> compare_integer_float(b, a);
        },
        left, right);
}

/** @internal @brief Applies one field's allowed values and numeric bounds to one scalar leaf. */
inline void validate_scalar_constraints(const Field& field, const Scalar& scalar,
                                        std::string_view path, ValidationErrors& errors)
{
    if (field.m_allowed_values &&
        std::find(field.m_allowed_values->begin(), field.m_allowed_values->end(), scalar) ==
            field.m_allowed_values->end())
    {
        std::vector<std::string> allowed;
        for (const auto& entry : *field.m_allowed_values)
            allowed.push_back(scalar_to_string(entry));
        errors.add(value_location(path) + ": expected one of [" +
                   as_comma_separated_list(std::move(allowed)) + "], got " +
                   scalar_to_string(scalar) + ".");
    }
    if (!field.m_min && !field.m_max)
        return;
    if (!is_numeric_kind(raw_single_to_kind(scalar)))
    {
        errors.add(value_location(path) + ": numeric bounds require a number, got " +
                   scalar_description(scalar) + ".");
        return;
    }
    if (field.m_min)
    {
        const auto order = compare_numbers(scalar, *field.m_min);
        if (field.m_min_exclusive ? order <= 0 : order < 0)
            errors.add(value_location(path) + ": expected a value " +
                       (field.m_min_exclusive ? "> " : ">= ") + scalar_to_string(*field.m_min) +
                       ", got " + scalar_to_string(scalar) + ".");
    }
    if (field.m_max)
    {
        const auto order = compare_numbers(scalar, *field.m_max);
        if (field.m_max_exclusive ? order >= 0 : order > 0)
            errors.add(value_location(path) + ": expected a value " +
                       (field.m_max_exclusive ? "< " : "<= ") + scalar_to_string(*field.m_max) +
                       ", got " + scalar_to_string(scalar) + ".");
    }
}

/** @internal @brief Checks the declaring field's length limits without revisiting its elements. */
inline void validate_array_length(const Field& field, std::size_t size, std::string_view path,
                                  ValidationErrors& errors)
{
    // Declaration validation rejects negative limits, making these explicit unsigned conversions
    // safe for both comparisons and diagnostics in consumers using -Wsign-conversion.
    if (field.m_min_elements && size < static_cast<std::size_t>(*field.m_min_elements))
        errors.add(array_length_error(path, static_cast<std::size_t>(*field.m_min_elements), size,
                                      "at least "));
    if (field.m_max_elements && size > static_cast<std::size_t>(*field.m_max_elements))
        errors.add(array_length_error(path, static_cast<std::size_t>(*field.m_max_elements), size,
                                      "at most "));
}
}  // namespace tiny_schema::detail
