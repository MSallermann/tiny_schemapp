// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Recursive schema validation and default insertion into an owned value tree.
 */
#include "schema_definition.hpp"

namespace tiny_schema
{
// Defined after Config so callbacks can use its typed accessors.
inline TableValue run_schema_validators(TableValue values, const Schema& schema,
                                        std::string_view path);

/** @internal @brief Normalizes each table entry once, then runs this table's validators. */
inline TableValue normalize_table_against_schema(const TableValue& raw_values, const Schema& schema,
                                                 std::string_view path);

namespace detail
{
/** @internal @brief Checks a discriminator and returns the selected schema without copying it. */
inline const Schema& select_tagged_schema(const TableValue& table, const TaggedTableType& tagged,
                                          std::string_view path)
{
    const auto it = table.find(tagged.discriminator);
    if (it == table.end() || !it->second.holds<Scalar>() ||
        !std::holds_alternative<std::string>(it->second.get<Scalar>()))
        throw Error("Tagged table '" + std::string{path} + "' needs a string discriminator '" +
                    tagged.discriminator + "'");
    const auto& tag = std::get<std::string>(it->second.get<Scalar>());
    const auto alternative = tagged.alternatives.find(tag);
    if (alternative == tagged.alternatives.end())
        throw Error("Unknown tag '" + tag + "' for tagged table '" + std::string{path} +
                    "'. Available tags: [" +
                    as_comma_separated_list(sorted_names(tagged.alternatives)) + "]");
    return *alternative->second;
}

inline Value normalize_value(const Value& value, const Type& type, std::string_view path,
                             const Field* field, const FieldConstraints* inherited,
                             bool apply_table_schemas)
{
    if (type.holds<SingleType>())
    {
        if (!value.holds<Scalar>())
            throw Error("Validation error for '" + std::string{path} + "': expected single, got " +
                        raw_value_type_name(value));
        const auto& scalar = value.get<Scalar>();
        validate_scalar(type.get<SingleType>().kind, scalar, path);
        if (field)
            validate_scalar_constraints(*field, scalar, path);
        for (auto constraints = inherited; constraints; constraints = constraints->parent)
            validate_scalar_constraints(*constraints->field, scalar, path);
        return value;
    }
    if (type.holds<ArrayType>())
    {
        if (!value.holds<ArrayValue>())
            throw Error("Validation error for '" + std::string{path} + "': expected array, got " +
                        raw_value_type_name(value));
        const auto& array = value.get<ArrayValue>();
        const auto& declaration = type.get<ArrayType>();
        if (declaration.exact_elements && array.size() != *declaration.exact_elements)
            throw Error("Validation error for '" + std::string{path} + "': expected " +
                        std::to_string(*declaration.exact_elements) + " elements, got " +
                        std::to_string(array.size()));
        if (field)
            validate_array_length(*field, array.size(), path);
        const FieldConstraints constraints{field, inherited};
        const auto* element_field = field ? field->m_array_element_field.get() : nullptr;
        std::optional<std::size_t> width;
        ArrayValue result;
        result.reserve(array.size());
        for (std::size_t index = 0; index < array.size(); ++index)
        {
            if (declaration.rectangular && declaration.element_type->holds<ArrayType>() &&
                array[index].holds<ArrayValue>())
            {
                const auto size = array[index].get<ArrayValue>().size();
                if (width && *width != size)
                    throw Error("Validation error for '" + std::string{path} +
                                "': nested arrays are not rectangular");
                width = size;
            }
            result.push_back(normalize_value(array[index], *declaration.element_type,
                                             std::string{path} + "[" + std::to_string(index) + "]",
                                             element_field, field ? &constraints : inherited,
                                             apply_table_schemas));
        }
        return Value{std::move(result)};
    }
    if (!value.holds<TableValue>())
        throw Error("Validation error for '" + std::string{path} + "': expected table, got " +
                    raw_value_type_name(value));
    const auto& table = value.get<TableValue>();
    const auto& schema = type.holds<TaggedTableType>()
                             ? select_tagged_schema(table, type.get<TaggedTableType>(), path)
                             : *type.get<TableType>().schema;
    if (!apply_table_schemas)
        return value;
    // Table children start their own field constraints; array bounds never cross into tables.
    return Value{normalize_table_against_schema(table, schema, path)};
}
}  // namespace detail

inline TableValue normalize_table_against_schema(const TableValue& raw_values, const Schema& schema,
                                                 std::string_view path)
{
    if (schema.tagged)
    {
        auto values = normalize_table_against_schema(
            raw_values, detail::select_tagged_schema(raw_values, *schema.tagged, path), path);
        return run_schema_validators(std::move(values), schema, path);
    }

    TableValue values_out{};
    std::unordered_set<std::string> known_names;

    for (const auto& desc : schema.fields) known_names.insert(desc.m_name);

    for (const auto& desc : schema.fields)
    {
        const std::string field_path = child_parameter_path(path, desc.m_name);
        const auto it = raw_values.find(desc.m_name);

        const Value* value;
        if (it != raw_values.end())
            value = &it->second;
        else if (desc.m_default_value.has_value())
            value = &*desc.m_default_value;
        else if (desc.m_optional)
            continue;
        else
            throw Error("Missing required parameter '" + field_path + "' of type `" +
                        parameter_type_name(desc.m_type) + "`");

        try
        {
            values_out.emplace(desc.m_name,
                               detail::normalize_value(*value, desc.m_type, field_path, &desc));
        }
        catch (...)
        {
            std::throw_with_nested(Error("Error while parsing parameter '" + field_path + "'"));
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
            throw Error("Unknown parameter '" + child_parameter_path(path, name) +
                        "'. Known parameters are: [" +
                        as_comma_separated_list(sorted_names(known_names)) + "]");
        }

        if (schema.extra_entry_field.has_value())
        {
            const auto entry_path = child_parameter_path(path, name);
            values_out.emplace(
                name, detail::normalize_value(value, schema.extra_entry_field->m_type, entry_path,
                                              &*schema.extra_entry_field));
        }
        else if (schema.extra_entry_type.has_value())
        {
            values_out.emplace(name, detail::normalize_value(value, schema.extra_entry_type.value(),
                                                             child_parameter_path(path, name)));
        }
        else
        {
            values_out.emplace(name, value);
        }
    }

    return run_schema_validators(std::move(values_out), schema, path);
}

/** @internal @brief Checks the schema definition and reports full diagnostic chains at the Config
 * boundary. */
inline TableValue normalize_config_values(const TableValue& raw_values, const Schema& schema,
                                          std::string_view path)
{
    try
    {
        schema.validate();
        return normalize_table_against_schema(raw_values, schema, path);
    }
    catch (const std::exception& error)
    {
        // Config is the validation boundary. Store the complete nested report in the
        // exception message so callers can log error.what() without extra boilerplate.
        throw Error(format_error(error));
    }
}

}  // namespace tiny_schema
