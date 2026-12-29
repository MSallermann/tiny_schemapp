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

/**
 * @internal
 * @brief Checks shape and constraints while producing owned, normalized values.
 * Defined after Schema. Schema-definition checks set apply_table_schemas=false:
 * they check default shapes and scalar constraints without running table validators.
 */
inline Value normalize_value(const Value& value, const Type& type, std::string_view path,
                             const Field* field = nullptr,
                             const FieldConstraints* inherited = nullptr,
                             bool apply_table_schemas = true);

/** @internal @brief Checks one scalar's declared kind and rejects non-finite floating values. */
inline void validate_scalar(const SingleParameterKind& expected, const Scalar& scalar,
                            std::string_view path)
{
    const auto actual = raw_single_to_kind(scalar);
    if (!is_same_kind(expected, actual))
        throw Error("Validation error for '" + std::string{path} + "': expected " +
                    std::string{single_kind_to_str(expected)} + ", got " +
                    std::string{single_kind_to_str(actual)});
    if (const auto* x = std::get_if<double>(&scalar))
    {
        static_assert(std::numeric_limits<double>::is_iec559 &&
                      sizeof(double) == sizeof(std::uint64_t));
        // Bit inspection remains reliable when callers compile with -ffast-math.
        if ((std::bit_cast<std::uint64_t>(*x) & UINT64_C(0x7ff0000000000000)) ==
            UINT64_C(0x7ff0000000000000))
            throw Error("Validation error for '" + std::string{path} +
                        "': floating-point value must be finite");
    }
}

/** @internal @brief Applies one field's allowed values and numeric bounds to one scalar leaf. */
inline void validate_scalar_constraints(const Field& field, const Scalar& scalar,
                                        std::string_view path)
{
    if (field.m_allowed_values &&
        std::find(field.m_allowed_values->begin(), field.m_allowed_values->end(), scalar) ==
            field.m_allowed_values->end())
    {
        std::vector<std::string> allowed;
        for (const auto& entry : *field.m_allowed_values)
            allowed.push_back(scalar_to_string(entry));
        throw Error("Validation error for '" + std::string{path} + "': expected one of [" +
                    as_comma_separated_list(std::move(allowed)) + "], got " +
                    scalar_to_string(scalar));
    }
    if (!field.m_min && !field.m_max)
        return;
    std::visit(
        [&](const auto& x)
        {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::same_as<T, double> || std::same_as<T, std::int64_t>)
            {
                if (field.m_min)
                {
                    const auto bound = read_scalar<T>(*field.m_min, path);
                    if (field.m_min_exclusive ? x <= bound : x < bound)
                        throw Error("Validation error for '" + std::string{path} +
                                    (field.m_min_exclusive ? "': must be greater than "
                                                           : "': below minimum value of ") +
                                    std::to_string(bound));
                }
                if (field.m_max)
                {
                    const auto bound = read_scalar<T>(*field.m_max, path);
                    if (field.m_max_exclusive ? x >= bound : x > bound)
                        throw Error("Validation error for '" + std::string{path} +
                                    (field.m_max_exclusive ? "': must be less than "
                                                           : "': above maximum value of ") +
                                    std::to_string(bound));
                }
            }
            else
                throw Error("Validation error for '" + std::string{path} +
                            "': bounds require numeric parameters");
        },
        scalar);
}

/** @internal @brief Checks the declaring field's length limits without revisiting its elements. */
inline void validate_array_length(const Field& field, std::size_t size, std::string_view path)
{
    if (field.m_min_elements && size < static_cast<std::size_t>(*field.m_min_elements))
        throw Error("Validation error for '" + std::string{path} +
                    "': less than minimum number of elements, which is " +
                    std::to_string(*field.m_min_elements));
    if (field.m_max_elements && size > static_cast<std::size_t>(*field.m_max_elements))
        throw Error("Validation error for '" + std::string{path} +
                    "': more than maximum number of elements, which is " +
                    std::to_string(*field.m_max_elements));
}
}  // namespace tiny_schema::detail
