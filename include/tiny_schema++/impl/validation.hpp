// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Runtime checks for value types, container shapes, and field constraints.
 */
#include "access.hpp"

namespace tiny_schema
{
inline void validate_single_against_kind(const SingleParameterKind& expected, const Scalar& scalar,
                                         std::string_view path)
{
    auto actual = raw_single_to_kind(scalar);

    if (!is_same_kind(expected, actual))
    {
        throw Error("Validation error for '" + std::string{path} + "': expected " +
                    std::string{single_kind_to_str(expected)} + ", got " +
                    std::string{single_kind_to_str(actual)});
    }
}

inline void validate_value_against_type(const Type& parameter_type, const Value& value,
                                        std::string_view path)
{
    parameter_type.visit(
        [&](const auto& t)
        {
            using T = std::decay_t<decltype(t)>;

            if constexpr (std::is_same_v<T, SingleType>)
            {
                if (!value.holds<Scalar>())
                {
                    throw Error("Validation error for parameter " + std::string{path} +
                                ": expected single, got " + raw_value_type_name(value));
                }

                validate_single_against_kind(t.kind, value.get<Scalar>(), path);
            }
            else if constexpr (std::is_same_v<T, ArrayType>)
            {
                if (!value.holds<ArrayValue>())
                {
                    throw Error("Validation error for parameter " + std::string{path} +
                                ": expected array, got " + raw_value_type_name(value));
                }

                const auto& arr = value.get<ArrayValue>();

                if (t.exact_elements.has_value() && arr.size() != t.exact_elements.value())
                {
                    throw Error("Validation error for '" + std::string{path} + "': expected " +
                                std::to_string(t.exact_elements.value()) + " elements, got " +
                                std::to_string(arr.size()));
                }

                if (t.rectangular && t.element_type->template holds<ArrayType>())
                {
                    std::optional<std::size_t> expected_nested_elements;
                    for (std::size_t i = 0; i < arr.size(); ++i)
                    {
                        if (!arr[i].holds<ArrayValue>())
                            continue;

                        const auto nested_elements = arr[i].get<ArrayValue>().size();
                        if (!expected_nested_elements.has_value())
                            expected_nested_elements = nested_elements;
                        else if (*expected_nested_elements != nested_elements)
                        {
                            throw Error("Validation error for '" + std::string{path} +
                                        "': nested arrays are not rectangular");
                        }
                    }
                }

                for (std::size_t i = 0; i < arr.size(); ++i)
                {
                    validate_value_against_type(*t.element_type, arr[i],
                                                std::string{path} + "[" + std::to_string(i) + "]");
                }
            }
            else if constexpr (std::is_same_v<T, TableType>)
            {
                if (!value.holds<TableValue>())
                {
                    throw Error("Validation error for '" + std::string{path} +
                                "': expected table, got " + raw_value_type_name(value));
                }
                // No further validation is needed here because it will be called in the recursive
                // `apply_schema` function
            }
            else if constexpr (std::is_same_v<T, TaggedTableType>)
            {
                if (!value.holds<TableValue>())
                {
                    throw Error("Validation error for '" + std::string{path} +
                                "': expected table, got " + raw_value_type_name(value));
                }

                const auto& table = value.get<TableValue>();
                const auto it = table.find(t.discriminator);
                if (it == table.end() || !it->second.template holds<Scalar>() ||
                    !std::holds_alternative<std::string>(it->second.template get<Scalar>()))
                {
                    throw Error("Tagged table '" + std::string{path} +
                                "' needs a string discriminator '" + t.discriminator + "'");
                }

                const auto& tag = std::get<std::string>(it->second.template get<Scalar>());
                if (!t.alternatives.contains(tag))
                {
                    throw Error("Unknown tag '" + tag + "' for tagged table '" + std::string{path} +
                                "'. Available tags: [" +
                                as_comma_separated_list(sorted_names(t.alternatives)) + "]");
                }
            }
        });
}

// Takes a Value and applies a function to each scalar leaf value
// NOTE: this will recurse into `Scalar` and arrays of `Scalar`, but *not*
// into the values of a `TableValue`
template <typename Func>
void for_each_scalar_leaf(const Value& value, std::string_view path, Func&& func)
{
    if (value.holds<Scalar>())
    {
        func(value.get<Scalar>(), path);
    }
    else if (value.holds<ArrayValue>())
    {
        const auto& arr = value.get<ArrayValue>();
        for (std::size_t i = 0; i < arr.size(); ++i)
        {
            for_each_scalar_leaf(arr[i], std::string{path} + "[" + std::to_string(i) + "]", func);
        }
    }
}

inline void validate_allowed_values(const Field& desc, const Value& value, std::string_view path)
{
    if (!desc.m_allowed_values.has_value())
        return;

    for_each_scalar_leaf(value, path,
                         [&](const Scalar& x, std::string_view leaf_path)
                         {
                             const bool ok = std::any_of(
                                 desc.m_allowed_values->begin(), desc.m_allowed_values->end(),
                                 [&](const Scalar& allowed) { return x == allowed; });

                             if (!ok)
                             {
                                 throw Error("Validation error for '" + std::string{leaf_path} +
                                             "': expected one of [" +
                                             [&]()
                                             {
                                                 std::vector<std::string> allowed;
                                                 allowed.reserve(desc.m_allowed_values->size());
                                                 for (const auto& entry : *desc.m_allowed_values)
                                                     allowed.push_back(scalar_to_string(entry));
                                                 return as_comma_separated_list(std::move(allowed));
                                             }() +
                                             "], got " + scalar_to_string(x));
                             }
                         });
}

inline void validate_finite(const Value& value, std::string_view path)
{
    for_each_scalar_leaf(value, path,
                         [](const Scalar& scalar, std::string_view leaf_path)
                         {
                             const auto* x = std::get_if<double>(&scalar);
                             if (x)
                             {
                                 static_assert(std::numeric_limits<double>::is_iec559 &&
                                               sizeof(double) == sizeof(std::uint64_t));
                                 constexpr std::uint64_t exponent_mask =
                                     UINT64_C(0x7ff0000000000000);
                                 const auto bits = std::bit_cast<std::uint64_t>(*x);

                                 // Inspect the exponent bits directly because this project is built
                                 // with -ffast-math, under which std::isfinite may be optimized to
                                 // always return true.
                                 if ((bits & exponent_mask) == exponent_mask)
                                 {
                                     throw Error("Validation error for '" + std::string{leaf_path} +
                                                 "': floating-point value must be finite");
                                 }
                             }
                         });
}

inline void validate_min_value(const Field& desc, const Value& value, std::string_view path)
{
    if (!desc.m_min.has_value())
    {
        return;
    }

    const Scalar& min_raw = desc.m_min.value();

    for_each_scalar_leaf(
        value, path,
        [&](const Scalar& scalar, const std::string_view leaf_path)
        {
            std::visit(
                [&](const auto& x)
                {
                    using T = std::decay_t<decltype(x)>;

                    if constexpr (!std::is_same_v<T, double> && !std::is_same_v<T, std::int64_t>)
                    {
                        throw Error("Validation error for '" + std::string{leaf_path} +
                                    "': min is only valid for numeric parameters");
                    }
                    else
                    {
                        const T min_ = detail::read_scalar<T>(min_raw, std::string{path} + "_min");

                        if (desc.m_min_exclusive ? x <= min_ : x < min_)
                        {
                            throw Error("Validation error for '" + std::string{leaf_path} +
                                        (desc.m_min_exclusive ? "': must be greater than "
                                                              : "': below minimum value of ") +
                                        std::to_string(min_));
                        }
                    }
                },
                scalar);
        });
}

inline void validate_max_value(const Field& desc, const Value& value, std::string_view path)
{
    if (!desc.m_max.has_value())
    {
        return;
    }

    const Scalar& max_raw = desc.m_max.value();

    for_each_scalar_leaf(
        value, path,
        [&](const Scalar& scalar, const std::string_view leaf_path)
        {
            std::visit(
                [&](const auto& x)
                {
                    using T = std::decay_t<decltype(x)>;

                    if constexpr (std::is_same_v<T, double> || std::is_same_v<T, std::int64_t>)
                    {
                        const T max_ = detail::read_scalar<T>(max_raw, std::string{path} + "_max");

                        if (desc.m_max_exclusive ? x >= max_ : x > max_)
                        {
                            throw Error("Validation error for parameter " + std::string{leaf_path} +
                                        (desc.m_max_exclusive ? ": must be less than "
                                                              : ": above maximum value of ") +
                                        std::to_string(max_));
                        }
                    }
                    else
                    {
                        throw Error("Validation error for parameter " + std::string{leaf_path} +
                                    ": max is only valid for numeric parameters");
                    }
                },
                scalar);
        });
}

inline void validate_min_elements(const Field& desc, const Value& value, std::string_view path)
{
    if (!desc.m_min_elements.has_value())
    {
        return;
    }

    if (!value.holds<ArrayValue>())
    {
        throw Error("Validation error for parameter " + std::string{path} +
                    ": min_elements is only valid for arrays");
    }

    const auto size = static_cast<int>(value.get<ArrayValue>().size());
    const auto min_elements = desc.m_min_elements.value();

    if (size < min_elements)
    {
        throw Error("Validation error for '" + std::string{path} +
                    "': less than minimum number of elements, which is " +
                    std::to_string(min_elements));
    }
}

inline void validate_max_elements(const Field& desc, const Value& value, std::string_view path)
{
    if (!desc.m_max_elements.has_value())
    {
        return;
    }

    if (!value.holds<ArrayValue>())
    {
        throw Error("Validation error for parameter " + std::string{path} +
                    ": max_elements is only valid for arrays");
    }

    const auto size = static_cast<int>(value.get<ArrayValue>().size());
    const auto max_elements = desc.m_max_elements.value();

    if (size > max_elements)
    {
        throw Error("Validation error for '" + std::string{path} +
                    "': more than maximum number of elements, which is " +
                    std::to_string(max_elements));
    }
}

inline void validate_value_against_field(const Field& desc, const Value& value,
                                         std::string_view path)
{
    validate_value_against_type(desc.m_type, value, path);
    if (desc.m_array_element_field)
    {
        const auto& elements = value.get<ArrayValue>();
        for (std::size_t i = 0; i < elements.size(); ++i)
        {
            validate_value_against_field(*desc.m_array_element_field, elements[i],
                                         std::string{path} + "[" + std::to_string(i) + "]");
        }
    }
    validate_finite(value, path);
    validate_min_elements(desc, value, path);
    validate_max_elements(desc, value, path);
    validate_allowed_values(desc, value, path);
    validate_min_value(desc, value, path);
    validate_max_value(desc, value, path);
}

}  // namespace tiny_schema
