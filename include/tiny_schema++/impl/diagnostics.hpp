// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Deterministic labels and paths for schema and value diagnostics.
 */
#include "value_core.hpp"

namespace tiny_schema::detail
{
/** @internal @brief Sorts and joins labels for deterministic diagnostics. */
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

/** @internal @brief Formats a scalar for error messages, quoting strings. */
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

/** @internal @brief Returns keys in stable order for schema checks and diagnostics. */
inline std::vector<std::string> sorted_names(const std::unordered_set<std::string>& names)
{
    std::vector<std::string> result{names.begin(), names.end()};
    std::sort(result.begin(), result.end());
    return result;
}

/** @internal @brief Returns keys in stable order for schema checks and diagnostics. */
inline std::vector<std::string> sorted_names(
    const std::unordered_map<std::string, std::shared_ptr<Schema>>& values)
{
    std::vector<std::string> names;
    names.reserve(values.size());
    for (const auto& [name, value] : values) names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

/** @internal @brief Extends a table path without adding a dot before a root key. */
inline std::string child_parameter_path(std::string_view parent, std::string_view child)
{
    if (parent.empty())
        return std::string{child};
    return std::string{parent} + "." + std::string{child};
}
}  // namespace tiny_schema::detail
