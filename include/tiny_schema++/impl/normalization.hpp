// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

// Validated value normalization and default insertion.
#include "conversion.hpp"

namespace tiny_schema
{
inline TableValue normalize_table_against_schema(const TableValue& raw_values,
                                                        const Schema&   schema,
                                                        std::string_view         path);

inline Value normalize_value_against_type(const Value& value,
                                                      const Type&     type,
                                                      std::string_view         path)
{
    // Normalization recursively validates container shape and applies nested table schemas. It
    // returns a separate value tree so defaults can be inserted without mutating parser output.
    validate_value_against_type(type, value, path);

    if (type.holds<SingleType>())
    {
        // Typed map entries reach normalization without a named field.
        validate_finite(value, path);
        return value;
    }

    if (type.holds<ArrayType>())
    {
        const auto& array_type = type.get<ArrayType>();
        const auto& arr        = value.get<ArrayValue>();

        ArrayValue out;
        out.reserve(arr.size());

        for (std::size_t i = 0; i < arr.size(); ++i)
        {
            out.push_back(
                normalize_value_against_type(arr[i],
                                             *array_type.element_type,
                                             std::string{path} + "[" + std::to_string(i) + "]"));
        }

        return Value{std::move(out)};
    }

    if (type.holds<TableType>())
    {
        const auto& table_type = type.get<TableType>();

        try
        {
            return Value{normalize_table_against_schema(
                value.get<TableValue>(), *table_type.schema, path)};
        }
        catch (...)
        {
            std::throw_with_nested(Error("Validation error when applying schema to '" +
                                                      std::string{path} + "'"));
        }
    }

    if (type.holds<TaggedTableType>())
    {
        const auto& tagged = type.get<TaggedTableType>();
        const auto& table  = value.get<TableValue>();
        const auto& tag    = std::get<std::string>(
            table.at(tagged.discriminator).get<Scalar>());
        const auto& schema = *tagged.alternatives.at(tag);

        try
        {
            return Value{normalize_table_against_schema(table, schema, path)};
        }
        catch (...)
        {
            std::throw_with_nested(Error("Validation error when applying tagged schema to '" +
                                        std::string{path} + "'"));
        }
    }

    throw Error("Internal error: unknown parameter type for parameter '" +
                             std::string{path} + "'");
}

inline TableValue normalize_table_against_schema(const TableValue& raw_values,
                                                        const Schema&   schema,
                                                        std::string_view         path)
{
    TableValue               values_out{};
    std::unordered_set<std::string> known_names;

    for (const auto& desc : schema.fields)
    {
        if (!known_names.insert(desc.m_name).second)
        {
            throw Error("Duplicate parameter field '" +
                                     child_parameter_path(path, desc.m_name) + "'");
        }
    }

    for (const auto& desc : schema.fields)
    {
        const std::string field_path = child_parameter_path(path, desc.m_name);
        const auto        it              = raw_values.find(desc.m_name);

        Value value;
        if (it != raw_values.end())
            value = it->second;
        else if (desc.m_default_value.has_value())
            value = desc.m_default_value.value();
        else if (desc.m_optional)
            continue;
        else
            throw Error("Missing required parameter '" + field_path +
                        "' of type `" + parameter_type_name(desc.m_type) + "`");

        try
        {
            validate_value_against_field(desc, value, field_path);
            values_out.emplace(desc.m_name,
                               normalize_value_against_type(value, desc.m_type, field_path));
        }
        catch (...)
        {
            std::throw_with_nested(
                Error("Error while parsing parameter '" + field_path + "'"));
        }
    }

    std::vector<std::string> raw_names;
    raw_names.reserve(raw_values.size());
    for (const auto& [name, value] : raw_values) raw_names.push_back(name);
    std::sort(raw_names.begin(), raw_names.end());

    for (const auto& name : raw_names)
    {
        if (known_names.contains(name))
        {
            continue;
        }

        const auto& value = raw_values.at(name);

        if (!schema.allow_extra_entries)
        {
            throw Error(
                "Unknown parameter '" + child_parameter_path(path, name) +
                "'. Known parameters are: [" +
                as_comma_separated_list(sorted_names(known_names)) + "]");
        }

        if (schema.extra_entry_field.has_value())
        {
            const auto entry_path = child_parameter_path(path, name);
            validate_value_against_field(*schema.extra_entry_field, value, entry_path);
            values_out.emplace(
                name,
                normalize_value_against_type(
                    value, schema.extra_entry_field->m_type, entry_path));
        }
        else if (schema.extra_entry_type.has_value())
        {
            values_out.emplace(
                name,
                normalize_value_against_type(
                    value, schema.extra_entry_type.value(), child_parameter_path(path, name)));
        }
        else
        {
            values_out.emplace(name, value);
        }
    }

    for (const auto& validator : schema.validators)
    {
        try
        {
            validator(values_out, path);
        }
        catch (...)
        {
            std::throw_with_nested(Error("Error while validating table '" +
                                        (path.empty() ? std::string{"<root>"}
                                                      : std::string{path}) +
                                        "'"));
        }
    }

    return values_out;
}

inline TableValue normalize_config_values(const TableValue& raw_values,
                                          const Schema&     schema,
                                          std::string_view  path)
{
    try
    {
        schema.validate();
        return normalize_value_against_type(raw_values, Type::table(schema), path)
            .get<TableValue>();
    }
    catch (const std::exception& error)
    {
        // Config is the validation boundary. Store the complete nested report in the
        // exception message so callers can log error.what() without extra boilerplate.
        throw Error(format_error(error));
    }
}

}  // namespace tiny_schema
