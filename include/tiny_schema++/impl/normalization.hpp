// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Recursive schema validation and default insertion into an owned value tree.
 */
#include "schema_definition.hpp"

namespace tiny_schema::detail
{
// Defined after Config so callbacks can use its typed accessors.
inline TableValue run_schema_validators(TableValue values, const Schema& schema,
                                        std::string_view path, ValidationErrors& errors);

/** @internal @brief Normalizes each table entry once, then runs this table's validators. */
inline TableValue normalize_table_against_schema(const TableValue& raw_values, const Schema& schema,
                                                 std::string_view path, ValidationErrors& errors,
                                                 const DefaultExpansion* defaults = nullptr,
                                                 const Schema* definitions = nullptr);

/** @internal @brief Checks a discriminator and returns the selected schema without copying it. */
inline const Schema& select_tagged_schema(const TableValue& table, const TaggedTableType& tagged,
                                          std::string_view path)
{
    const auto it = table.find(tagged.discriminator);
    if (it == table.end() || !it->second.holds<Scalar>() ||
        !std::holds_alternative<std::string>(it->second.get<Scalar>()))
        throw ValueError("Tagged table '" + std::string{path} + "' needs a string discriminator '" +
                         tagged.discriminator + "'");
    const auto& tag = std::get<std::string>(it->second.get<Scalar>());
    const auto alternative = tagged.alternatives.find(tag);
    if (alternative == tagged.alternatives.end())
        throw ValueError("Unknown tag '" + tag + "' for tagged table '" + std::string{path} +
                         "'. Available tags: [" +
                         as_comma_separated_list(sorted_names(tagged.alternatives)) + "]");
    return *alternative->second;
}

template <bool Normalize>
inline std::conditional_t<Normalize, Value, void> normalize_value(
    const Value& value, const Type& type, std::string_view path, ValidationErrors& errors,
    const Field* field, const FieldConstraints* inherited, ArrayShape* shape, std::size_t depth,
    NormalizationContext context)
{
    if (type.holds<AnyType>())
    {
        if constexpr (Normalize)
            return value;
        else
            return;
    }
    if (value.holds<Null>())
    {
        if (field && field->m_optional)
        {
            if constexpr (Normalize)
                return value;
            else
                return;
        }
        errors.add(type_mismatch(path, parameter_type_name(type), value));
        if constexpr (Normalize)
            return Value{};
        else
            return;
    }
    if (!shape && type.holds<ArrayType>())
    {
        // One observation set per array field, shared through its recursive walk.
        // Only this boundary appends shape context, so errors remain concise.
        ArrayShape observed;
        const auto first_error = errors.messages.size();
        try
        {
            if constexpr (Normalize)
            {
                auto result = normalize_value(value, type, path, errors, field, inherited,
                                              &observed, 0, context);
                if (errors.messages.size() != first_error && scalar_leaf_type(type))
                {
                    // This diagnostic suffix is distinct from the enclosing normalization context.
                    const auto shape_context = expected_shape(type);
                    for (auto i = first_error; i < errors.messages.size(); ++i)
                        errors.messages[i] += shape_context;
                }
                return result;
            }
            else
                return normalize_value<false>(value, type, path, errors, field, inherited,
                                              &observed, 0, context);
        }
        catch (const ValueError& error)
        {
            if (scalar_leaf_type(type))
                throw ValueError(format_error(error) + expected_shape(type));
            throw;
        }
    }
    if (type.holds<SingleType>() || type.holds<ScalarType>())
    {
        if (!errors.check(
                [&]
                {
                    if (!value.holds<Scalar>())
                        throw ValueError(type_mismatch(path, parameter_type_name(type), value));
                    const auto& scalar = value.get<Scalar>();
                    if (!accepts_scalar_kind(type, raw_single_to_kind(scalar)))
                        throw ValueError(type_mismatch(path, parameter_type_name(type), value));
                    validate_scalar(raw_single_to_kind(scalar), scalar, path);
                }))
        {
            if constexpr (Normalize)
                return Value{};
            else
                return;
        }
        const auto& scalar = value.get<Scalar>();
        if (field)
            validate_scalar_constraints(*field, scalar, path, errors);
        for (auto constraints = inherited; constraints; constraints = constraints->parent)
            validate_scalar_constraints(*constraints->field, scalar, path, errors);
        if constexpr (Normalize)
            return value;
        else
            return;
    }
    if (type.holds<ArrayType>())
    {
        if (!value.holds<ArrayValue>())
        {
            errors.add(type_mismatch(path, parameter_type_name(type), value));
            if constexpr (Normalize)
                return Value{};
            else
                return;
        }
        const auto& array = value.get<ArrayValue>();
        const auto& declaration = type.get<ArrayType>();
        if (declaration.exact_elements && array.size() != *declaration.exact_elements)
            errors.add(array_length_error(path, *declaration.exact_elements, array.size()));
        if (field)
            validate_array_length(*field, array.size(), path, errors);
        // Explicit lengths take precedence over a length inferred from another row.
        // Record the declared extent even for a short row, avoiding misleading
        // inferred-length errors on later rows while still checking all elements.
        errors.check(
            [&]
            { shape->observe(depth, declaration.exact_elements.value_or(array.size()), path); });
        const FieldConstraints constraints{field, inherited};
        const auto* element_field = field ? field->m_array_element_field.get() : nullptr;
        ArrayValue result;
        if constexpr (Normalize)
            result.reserve(array.size());
        for (std::size_t index = 0; index < array.size(); ++index)
        {
            if (!declaration.rectangular)
                shape->reset_children(depth);
            const auto element_path = std::string{path} + "[" + std::to_string(index) + "]";
            if constexpr (Normalize)
                result.push_back(normalize_value(
                    array[index], *declaration.element_type, element_path, errors, element_field,
                    field ? &constraints : inherited, shape, depth + 1, context));
            else
                normalize_value<false>(array[index], *declaration.element_type, element_path,
                                       errors, element_field, field ? &constraints : inherited,
                                       shape, depth + 1, context);
        }
        if constexpr (Normalize)
            return Value{std::move(result)};
        else
            return;
    }
    if (!value.holds<TableValue>())
    {
        errors.add(type_mismatch(path, "a table", value));
        if constexpr (Normalize)
            return Value{};
        else
            return;
    }
    const auto& table = value.get<TableValue>();
    // Definition checks inspect only the shape of table defaults. A self marker
    // is a leaf in the declaration, so checking it never unfolds the schema.
    if constexpr (!Normalize)
        if (type.holds<RefType>())
            return;
    const Schema* schema = nullptr;
    if (!errors.check(
            [&]
            {
                if (type.holds<RefType>())
                    schema = &resolve_reference(type.get<RefType>(), context.self_schema,
                                                context.definitions, path);
                else
                    schema = type.holds<TaggedTableType>()
                                 ? &select_tagged_schema(table, type.get<TaggedTableType>(), path)
                                 : type.get<TableType>().schema.get();
            }))
    {
        if constexpr (Normalize)
            return Value{};
        else
            return;
    }
    // Table children start their own field constraints; array bounds never cross into tables.
    if constexpr (Normalize)
        return Value{normalize_table_against_schema(table, *schema, path, errors, context.defaults,
                                                    context.definitions)};
}

inline TableValue normalize_table_against_schema(const TableValue& raw_values, const Schema& schema,
                                                 std::string_view path, ValidationErrors& errors,
                                                 const DefaultExpansion* defaults,
                                                 const Schema* definitions)
{
    definitions = definition_scope(schema, definitions);
    // This table may still be valid when an earlier sibling failed. Only its own
    // subtree's errors prevent callbacks from observing a partial configuration.
    const auto first_error = errors.messages.size();
    if (schema.tagged)
    {
        const Schema* selected = nullptr;
        if (!errors.check([&]
                          { selected = &select_tagged_schema(raw_values, *schema.tagged, path); }))
            return {};
        auto values = normalize_table_against_schema(raw_values, *selected, path, errors, defaults,
                                                     definitions);
        if (errors.messages.size() != first_error)
            return values;
        return run_schema_validators(std::move(values), schema, path, errors);
    }

    TableValue values_out{};
    values_out.reserve(raw_values.size() + schema.fields.size());

    for (const auto& desc : schema.fields)
    {
        const std::string field_path = child_parameter_path(path, desc.m_name);
        const auto it = raw_values.find(desc.m_name);

        const Value* value;
        const DefaultExpansion expansion{&desc, defaults, definitions};
        NormalizationContext context{&schema, defaults, definitions};
        if (it != raw_values.end())
            value = &it->second;
        else if (desc.m_default_value.has_value())
        {
            if (defaults && defaults->contains(desc, definitions))
            {
                errors.add(field_path + ": recursive default expansion cannot terminate.");
                continue;
            }
            value = &*desc.m_default_value;
            context.defaults = &expansion;
        }
        else if (desc.m_optional)
            continue;
        else
        {
            errors.add(field_path + ": missing required value; expected " +
                       parameter_type_name(desc.m_type) + ".");
            continue;
        }

        values_out.emplace(desc.m_name, normalize_value(*value, desc.m_type, field_path, errors,
                                                        &desc, nullptr, nullptr, 0, context));
    }

    // Declared entries are already normalized. Sort only the remaining entries,
    // borrowing their keys and values so callback/error ordering stays deterministic.
    std::vector<const TableValue::value_type*> extra_entries;
    for (const auto& entry : raw_values)
        if (!values_out.contains(entry.first))
            extra_entries.push_back(&entry);
    std::sort(extra_entries.begin(), extra_entries.end(),
              [](const auto* a, const auto* b) { return a->first < b->first; });

    for (const auto* entry : extra_entries)
    {
        const auto& [name, value] = *entry;
        if (!schema.allow_extra_entries)
        {
            std::vector<std::string> known_names;
            known_names.reserve(schema.fields.size());
            for (const auto& field : schema.fields) known_names.push_back(field.m_name);
            errors.add("Unknown parameter '" + child_parameter_path(path, name) +
                       "'. Known parameters are: [" +
                       as_comma_separated_list(std::move(known_names)) + "]");
            continue;
        }

        if (schema.extra_entry_field.has_value())
        {
            const auto entry_path = child_parameter_path(path, name);
            values_out.emplace(
                name, normalize_value(value, schema.extra_entry_field->m_type, entry_path, errors,
                                      &*schema.extra_entry_field, nullptr, nullptr, 0,
                                      {&schema, defaults, definitions}));
        }
        else if (schema.extra_entry_type.has_value())
        {
            values_out.emplace(
                name, normalize_value(value, schema.extra_entry_type.value(),
                                      child_parameter_path(path, name), errors, nullptr, nullptr,
                                      nullptr, 0, {&schema, defaults, definitions}));
        }
        else
        {
            values_out.emplace(name, value);
        }
    }

    if (errors.messages.size() != first_error)
        return values_out;
    return run_schema_validators(std::move(values_out), schema, path, errors);
}

/** @internal @brief Checks the schema definition and reports full diagnostic chains at the Config
 * boundary. */
inline TableValue normalize_config_values(const TableValue& raw_values, const Schema& schema,
                                          std::string_view path)
{
    try
    {
        schema.validate();
        ValidationErrors errors;
        auto values = normalize_table_against_schema(raw_values, schema, path, errors);
        errors.throw_if_any();
        return values;
    }
    catch (const ValueError&)
    {
        throw;
    }
    catch (const std::exception& error)
    {
        // Config is the validation boundary. Store the complete nested report in the
        // exception message so callers can log error.what() without extra boilerplate.
        throw ValueError(format_error(error));
    }
}

}  // namespace tiny_schema::detail
