// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

// Conversion from ordinary C++ containers into schema values.
#include "schema_definition.hpp"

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
