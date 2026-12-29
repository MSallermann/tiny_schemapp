// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief TOML parsing and writing for schema values and validated configurations.
 */
#include <fstream>
#include <sstream>

#include <toml++/toml.hpp>

#include "schema.hpp"

namespace tiny_schema
{
namespace toml
{
inline TableValue to_raw_parameters(const ::toml::table& tbl);

inline Scalar node_to_raw_single(const ::toml::node& node, const std::string& key)
{
    if (node.is_floating_point())
        return *node.value<double>();
    if (node.is_integer())
        return *node.value<std::int64_t>();
    if (node.is_boolean())
        return *node.value<bool>();
    if (node.is_string())
        return *node.value<std::string>();

    throw Error("Unsupported scalar value for parameter '" + key + "'");
}

inline Value node_to_raw_value(const ::toml::node& node, const std::string& key)
{
    if (const auto* tbl = node.as_table())
    {
        return to_raw_parameters(*tbl);
    }

    if (const auto* arr = node.as_array())
    {
        ArrayValue values;
        values.reserve(arr->size());

        for (const auto& elem : *arr)
        {
            values.push_back(node_to_raw_value(elem, key));
        }

        return Value{std::move(values)};
    }

    return Value{node_to_raw_single(node, key)};
}

inline TableValue to_raw_parameters(const ::toml::table& tbl)
{
    TableValue values{};

    for (const auto& [name, node] : tbl)
    {
        const auto key = std::string{name.str()};
        values.emplace(key, node_to_raw_value(node, key));
    }

    return values;
}

inline TableValue from_file(const std::string_view filename)
{
    try
    {
        auto tbl = ::toml::parse_file(filename);
        return to_raw_parameters(tbl);
    }
    catch (...)
    {
        std::throw_with_nested(Error("Error when trying to parse " + std::string{filename}));
    }
}

// Load a domain object through the same schema and construction protocol used by Config.
template <typename T>
    requires HasSchema<T> && ConstructibleFromConfig<T>
T load(std::string_view filename)
{
    try
    {
        const Config config(from_file(filename), T::schema(), std::string{filename});
        return T::from_config(config);
    }
    catch (...)
    {
        std::throw_with_nested(
            Error("Error when loading configuration from " + std::string{filename}));
    }
}

// Convert values to an independent TOML tree. Tables also represent named maps.
inline ::toml::table to_table(const TableValue& values);

namespace detail
{
inline ::toml::array raw_array_to_table(const ArrayValue& values)
{
    ::toml::array result;
    for (const auto& value : values)
    {
        if (value.holds<TableValue>())
        {
            result.push_back(to_table(value.get<TableValue>()));
        }
        else if (value.holds<ArrayValue>())
        {
            result.push_back(raw_array_to_table(value.get<ArrayValue>()));
        }
        else
        {
            std::visit([&](const auto& scalar) { result.push_back(scalar); }, value.get<Scalar>());
        }
    }
    return result;
}
}  // namespace detail

inline ::toml::table to_table(const TableValue& values)
{
    ::toml::table result;
    for (const auto& entry : values)
    {
        const auto& name = entry.first;
        const auto& value = entry.second;
        if (value.holds<TableValue>())
        {
            result.insert(name, to_table(value.get<TableValue>()));
        }
        else if (value.holds<ArrayValue>())
        {
            result.insert(name, detail::raw_array_to_table(value.get<ArrayValue>()));
        }
        else
        {
            std::visit([&](const auto& scalar) { result.insert(name, scalar); },
                       value.get<Scalar>());
        }
    }
    return result;
}

// Normalized values include defaults, including those in nested tables.
inline ::toml::table to_table(const Config& parameters)
{
    return to_table(parameters.values());
}

template <ConvertibleToConfig T>
::toml::table to_table(const T& value)
{
    return to_table(value.to_config());
}

inline std::string to_string(const TableValue& values)
{
    std::ostringstream output;
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << ::toml::toml_formatter{to_table(values)};
    return output.str();
}

inline std::string to_string(const Config& parameters)
{
    return to_string(parameters.values());
}

template <ConvertibleToConfig T>
std::string to_string(const T& value)
{
    return to_string(value.to_config());
}

// Creates or overwrites the file. I/O failures (including close) are reported;
// writing is not atomic, so an I/O failure may leave a partial file.
inline void write_file(const TableValue& values, std::string_view filename)
{
    try
    {
        // Finish conversion before opening/truncating the destination.
        const auto text = to_string(values);
        std::ofstream output;
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.open(std::string{filename}, std::ios::out | std::ios::binary | std::ios::trunc);
        output << text;
        output.close();
    }
    catch (...)
    {
        std::throw_with_nested(Error("Error when trying to write " + std::string{filename}));
    }
}

inline void write_file(const Config& parameters, std::string_view filename)
{
    write_file(parameters.values(), filename);
}

template <ConvertibleToConfig T>
void write_file(const T& value, std::string_view filename)
{
    write_file(value.to_config(), filename);
}

}  // namespace toml
}  // namespace tiny_schema
