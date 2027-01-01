// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Deterministic labels and paths for schema and value diagnostics.
 */
#include "value_core.hpp"
#include <charconv>

namespace tiny_schema::detail
{
/**
 * @internal
 * @brief Marks an Error whose message already identifies the failing value.
 * Conversion boundaries pass these through instead of adding a path at every
 * recursion level. User exceptions are wrapped once and retain their nested cause.
 * Applications continue to catch Error; this marker is not a separate public API.
 */
class ValueError : public Error
{
   public:
    using Error::Error;
};

/**
 * @internal
 * @brief Collects independent input failures in traversal order for one Config.
 * Declaration checks use collect=false to stop at the first invalid schema/default.
 * Only value errors are captured by check(); unrelated implementation exceptions
 * propagate. Partial normalized values must not escape when messages is nonempty.
 */
struct ValidationErrors
{
    bool collect = true;
    std::vector<std::string> messages{};

    /** @brief Records one complete diagnostic, or throws immediately in declaration checks. */
    void add(std::string message)
    {
        if (!collect)
            throw ValueError(std::move(message));
        messages.push_back(std::move(message));
    }

    /** @brief Runs a value check; false means checks depending on it must be skipped. */
    template <typename Check>
    bool check(Check&& operation)
    {
        try
        {
            operation();
            return true;
        }
        catch (const ValueError& error)
        {
            if (!collect)
                throw;
            messages.push_back(format_error(error));
            return false;
        }
    }

    /** @brief Throws a complete report, keeping a single diagnostic concise. */
    void throw_if_any() const
    {
        if (messages.empty())
            return;
        if (messages.size() == 1)
            throw ValueError(messages.front());
        std::string report =
            "Configuration validation failed (" + std::to_string(messages.size()) + " errors):";
        for (const auto& message : messages)
        {
            report += "\n  ";
            for (char ch : message)
            {
                report += ch;
                if (ch == '\n')
                    report += "  ";
            }
        }
        throw ValueError(std::move(report));
    }
};

/** @internal @brief Uses an explicit root label when no diagnostic path was supplied. */
inline std::string value_location(std::string_view path)
{
    return path.empty() ? "<root>" : std::string{path};
}

/**
 * @internal
 * @brief Quotes and escapes text, limiting previews without cutting UTF-8 characters.
 * Pass the full byte length for paths, which must never be abbreviated.
 */
inline std::string quoted_text(std::string_view text, std::size_t limit = 80)
{
    auto length = std::min(text.size(), limit);
    while (length < text.size() && length > 0 &&
           (static_cast<unsigned char>(text[length]) & 0xc0) == 0x80)
        --length;
    std::string result = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (char byte : text.substr(0, length))
    {
        // Classify bytes as unsigned explicitly, avoiding sign-conversion warnings for UTF-8 text.
        const auto ch = static_cast<unsigned char>(byte);
        switch (ch)
        {
            case '"':
                result += "\\\"";
                break;
            case '\\':
                result += "\\\\";
                break;
            case '\n':
                result += "\\n";
                break;
            case '\r':
                result += "\\r";
                break;
            case '\t':
                result += "\\t";
                break;
            default:
                if (ch < 0x20 || ch == 0x7f)
                {
                    result += "\\u00";
                    result += hex[ch >> 4];
                    result += hex[ch & 0xf];
                }
                else
                    result += static_cast<char>(ch);
        }
    }
    result += '"';
    if (length < text.size())
        result += "... (" + std::to_string(text.size()) + " bytes)";
    return result;
}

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
                return quoted_text(value);
            else if constexpr (std::is_same_v<T, bool>)
                return value ? "true" : "false";
            else if constexpr (std::same_as<T, double>)
            {
                // Shortest round-trippable decimal, independent of the current locale.
                char buffer[128];
                const auto result = std::to_chars(std::begin(buffer), std::end(buffer), value,
                                                  std::chars_format::general);
                return std::string(buffer, result.ptr);
            }
            else
                return std::to_string(value);
        },
        scalar);
}

/** @internal @brief Describes a scalar value and its kind without losing small numeric values. */
inline std::string scalar_description(const Scalar& scalar)
{
    return scalar_to_string(scalar) + " (" +
           std::string{single_kind_to_str(raw_single_to_kind(scalar))} + ")";
}

/** @internal @brief Summarizes an actual value without printing an entire array or table. */
inline std::string value_description(const Value& value)
{
    if (value.holds<Null>())
        return "null";
    if (value.holds<Scalar>())
        return scalar_description(value.get<Scalar>());
    if (value.holds<ArrayValue>())
    {
        const auto size = value.get<ArrayValue>().size();
        return "an array of " + std::to_string(size) + (size == 1 ? " element" : " elements");
    }
    const auto size = value.get<TableValue>().size();
    return "a table with " + std::to_string(size) + (size == 1 ? " entry" : " entries");
}

/** @internal @brief Describes the expected value at one level in ordinary language. */
inline std::string parameter_type_name(const Type& type)
{
    if (type.holds<AnyType>())
        return "a value";
    if (type.holds<SingleType>())
    {
        const auto& kind = type.get<SingleType>().kind;
        return (std::holds_alternative<IntKind>(kind) ? "an " : "a ") +
               std::string{single_kind_to_str(kind)};
    }
    if (type.holds<ScalarType>())
    {
        if (is_numeric_type(type))
            return "a number";
        std::vector<std::string> kinds;
        for (const auto& kind : scalar_kinds)
            if (type.get<ScalarType>().accepts(kind))
                kinds.emplace_back(single_kind_to_str(kind));
        return kinds.size() == scalar_kinds.size()
                   ? "a scalar"
                   : "a scalar of kind [" + as_comma_separated_list(std::move(kinds)) + "]";
    }
    if (!type.holds<ArrayType>())
        return "a table";
    const auto& array = type.get<ArrayType>();
    std::string result = "an array of ";
    if (array.exact_elements)
        result += std::to_string(*array.exact_elements) + " ";
    if (array.element_type->holds<SingleType>())
        result += single_kind_to_str(array.element_type->get<SingleType>().kind);
    else if (array.element_type->holds<ScalarType>())
        result += is_numeric_type(*array.element_type) ? "number" : "scalar";
    else if (array.element_type->holds<AnyType>())
        result += "value";
    else
        result += array.element_type->holds<ArrayType>() ? "array" : "table";
    if (array.exact_elements != 1)
        result += "s";
    return result;
}

/** @internal @brief Formats a type mismatch shared by validation and conversion. */
inline std::string type_mismatch(std::string_view path, std::string_view expected,
                                 const Value& value)
{
    return value_location(path) + ": expected " + std::string{expected} + ", got " +
           value_description(value) + ".";
}

/** @internal @brief Formats exact or inclusive array length requirements with the actual size. */
inline std::string array_length_error(std::string_view path, std::size_t expected,
                                      std::size_t actual, std::string_view qualifier = "")
{
    return value_location(path) + ": expected " + std::string{qualifier} +
           std::to_string(expected) + (expected == 1 ? " element, got " : " elements, got ") +
           std::to_string(actual) + ".";
}

/** @internal @brief Adds declared shape context without inventing a shape for ragged input. */
inline std::string expected_shape(const std::vector<std::optional<std::size_t>>& dimensions)
{
    std::string result = "\n  Expected shape: [";
    bool dynamic = false;
    for (std::size_t axis = 0; axis < dimensions.size(); ++axis)
    {
        if (axis)
            result += ", ";
        if (dimensions[axis])
            result += std::to_string(*dimensions[axis]);
        else
        {
            result += "*";
            dynamic = true;
        }
    }
    return result + "]" + (dynamic ? " (* means any length)." : ".");
}

/** @internal @brief Extracts the contiguous array dimensions from a field's type for an error. */
inline std::string expected_shape(const Type& type)
{
    std::vector<std::optional<std::size_t>> dimensions;
    const Type* current = &type;
    while (current->holds<ArrayType>())
    {
        const auto& array = current->get<ArrayType>();
        dimensions.push_back(array.exact_elements);
        current = array.element_type.get();
    }
    return expected_shape(dimensions);
}

/**
 * @internal
 * @brief Remembers the first extent and its location at each rectangular array depth.
 * Schema validation and Tensor conversion share these checks. A non-rectangular
 * array resets deeper observations for each child, allowing independent ragged
 * subtrees while fully rectangular tensors share dimensions across all planes.
 */
struct ArrayShape
{
    struct Dimension
    {
        std::size_t size;
        std::string path;
    };
    std::vector<Dimension> dimensions;

    /** @brief Records an axis or reports the first array whose extent it must match. */
    void observe(std::size_t depth, std::size_t size, std::string_view path)
    {
        if (depth == dimensions.size())
            dimensions.push_back({size, std::string{path}});
        else if (dimensions[depth].size != size)
            throw ValueError(
                value_location(path) + ": expected " + std::to_string(dimensions[depth].size) +
                (dimensions[depth].size == 1 ? " element to match " : " elements to match ") +
                value_location(dimensions[depth].path) + ", got " + std::to_string(size) +
                ".\n  Arrays along this dimension must have "
                "the same length.");
    }

    /** @brief Ends shared extent checks below a dimension whose children may differ. */
    void reset_children(std::size_t depth)
    {
        if (dimensions.size() > depth + 1)
            dimensions.resize(depth + 1);
    }
};

/** @internal @brief Returns keys in stable order for schema checks and diagnostics. */
template <typename T>
inline std::vector<std::string> sorted_names(const std::unordered_map<std::string, T>& values)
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
    // Dots and indices are structural; quote literal keys that would be ambiguous.
    const bool simple = !child.empty() && std::all_of(child.begin(), child.end(),
                                                      [](unsigned char ch)
                                                      {
                                                          return (ch >= 'a' && ch <= 'z') ||
                                                                 (ch >= 'A' && ch <= 'Z') ||
                                                                 (ch >= '0' && ch <= '9') ||
                                                                 ch == '_' || ch == '-';
                                                      });
    if (!simple)
        return std::string{parent} + "[" + quoted_text(child, child.size()) + "]";
    if (parent.empty())
        return std::string{child};
    return std::string{parent} + "." + std::string{child};
}
}  // namespace tiny_schema::detail
