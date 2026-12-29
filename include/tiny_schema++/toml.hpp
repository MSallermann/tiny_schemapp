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
/** @brief Copies a parsed TOML table into the format-independent value model. */
inline TableValue to_raw_parameters(const ::toml::table& tbl);

namespace detail
{

/** @internal @brief Reads a supported TOML scalar or reports its key on failure. */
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

/** @internal @brief Recursively copies TOML nodes into owned schema values. */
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

}  // namespace detail

inline TableValue to_raw_parameters(const ::toml::table& tbl)
{
    TableValue values{};
    values.reserve(tbl.size());

    for (const auto& [name, node] : tbl)
    {
        const auto key = std::string{name.str()};
        values.emplace(key, detail::node_to_raw_value(node, key));
    }

    return values;
}

/** @brief Parses a TOML file into raw values without applying a schema. */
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

/**
 * @brief Loads a table under an explicit schema, then uses the default or local converter.
 * Converters do not infer schema constraints.
 */
template <typename T, typename Conversion = converter<T>>
    requires tiny_schema::detail::ReadableAs<T, Conversion>
T load(std::string_view filename, const Schema& schema, const Conversion& conversion = {})
{
    try
    {
        Config config(from_file(filename), schema, std::string{filename});
        const Value value{std::move(config).values()};
        return ValueView(value, std::string{filename}).template as<T>(conversion);
    }
    catch (...)
    {
        std::throw_with_nested(
            Error("Error when loading configuration from " + std::string{filename}));
    }
}

/** @brief Loads with T::schema() and the type's default converter. */
template <typename T>
    requires tiny_schema::detail::ReadableAs<T, converter<T>> && requires {
        { T::schema() } -> std::convertible_to<Schema>;
    }
T load(std::string_view filename)
{
    return load<T>(filename, T::schema());
}

namespace detail
{
/**
 * @internal
 * @brief Parses directly into a binding, which owns both validation and construction.
 * This path has no independent caller-supplied schema to apply before conversion.
 */
template <typename Binding>
auto load_binding(std::string_view filename, const Binding& binding)
{
    try
    {
        const Value value{from_file(filename)};
        return binding.read(ValueView(value, std::string{filename}));
    }
    catch (...)
    {
        std::throw_with_nested(
            Error("Error when loading configuration from " + std::string{filename}));
    }
}
}  // namespace detail

/** @brief Loads a record using the binding's schema and conversion in one operation. */
template <typename T>
T load(std::string_view filename, const RecordBinding<T>& binding)
{
    return detail::load_binding(filename, binding);
}

/** @brief Loads an owned polymorphic value using the tagged binding's schema. */
template <typename Base>
    requires std::has_virtual_destructor_v<Base>
std::unique_ptr<Base> load(std::string_view filename, const TaggedBinding<Base>& binding)
{
    return detail::load_binding(filename, binding);
}

// Convert values to an independent TOML tree. Tables also represent named maps.
inline ::toml::table to_table(const TableValue& values);

namespace detail
{
/** @internal @brief Recursively writes array elements into an owning TOML array. */
inline ::toml::array raw_array_to_table(const ArrayValue& values)
{
    ::toml::array result;
    result.reserve(values.size());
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

/** @brief Serializes through a converter; the converted root must be a table. */
template <typename T, typename Conversion = converter<T>>
    requires(tiny_schema::detail::WritableAs<T, Conversion>)::toml::table
to_table(const T& value, const Conversion& conversion = {})
{
    const auto encoded = to_value(value, conversion);
    if (!encoded.template holds<TableValue>())
        throw Error("TOML serialization requires a table at the root");
    return to_table(encoded.template get<TableValue>());
}

/** @brief Formats the same converter-produced table used by to_table() and write_file(). */
template <typename T, typename Conversion = converter<T>>
    requires(tiny_schema::detail::WritableAs<T, Conversion>)
std::string to_string(const T& value, const Conversion& conversion = {})
{
    std::ostringstream output;
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << ::toml::toml_formatter{to_table(value, conversion)};
    return output.str();
}

// Creates or overwrites the file. I/O failures (including close) are reported;
// writing is not atomic, so an I/O failure may leave a partial file.
template <typename T, typename Conversion = converter<T>>
    requires(tiny_schema::detail::WritableAs<T, Conversion>)
void write_file(const T& value, std::string_view filename, const Conversion& conversion = {})
{
    try
    {
        // Finish conversion before opening/truncating the destination.
        const auto text = to_string(value, conversion);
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

}  // namespace toml
}  // namespace tiny_schema
