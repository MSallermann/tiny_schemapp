// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

// The public schema contract and schema-definition validation.
#include "validation.hpp"

namespace tiny_schema
{
struct Schema
{
    // Closed schemas reject keys not listed in fields. Map fields internally use an
    // open schema whose extra entry type/field validates every arbitrary key against the same
    // value specification.
    std::vector<Field> fields;

    bool                                  allow_extra_entries = false;
    std::optional<Type>                   extra_entry_type    = std::nullopt;
    std::optional<Field>                  extra_entry_field   = std::nullopt;
    // Validators see the normalized table, so defaults and nested validation are already done.
    std::vector<std::function<void(const TableValue&, std::string_view)>> validators;

    Schema() = default;
    Schema(std::initializer_list<Field> init) : fields(init) {}

    Schema& add_validator(
        std::function<void(const TableValue&, std::string_view)> validator)
    {
        if (!validator) throw Error("A schema validator cannot be empty");
        validators.push_back(std::move(validator));
        return *this;
    }

    void validate() const;

    std::unordered_set<std::string> known_names() const
    {
        std::unordered_set<std::string> known_names;

        for (const auto& desc : fields)
        {
            known_names.insert(desc.m_name);
        }
        return known_names;
    }
};

inline Field Field::Tagged(const std::string& name,
                           const std::string& discriminator,
                           const std::unordered_map<std::string, Schema>& alternatives)
{
    std::unordered_map<std::string, std::shared_ptr<Schema>> tagged_alternatives;
    tagged_alternatives.reserve(alternatives.size());

    for (const auto& [tag, payload] : alternatives)
    {
        if (tag.empty()) throw Error("A tagged table alternative cannot have an empty tag");
        if (payload.known_names().contains(discriminator))
            throw Error("Tagged table payload for '" + name + "' must not declare '" +
                        discriminator + "'");

        auto schema = std::make_shared<Schema>();
        schema->fields.emplace_back(
            Field::String(discriminator)
                .allowed_values({Scalar{tag}})
                .default_value(Scalar{tag}));
        schema->fields.insert(schema->fields.end(), payload.fields.begin(), payload.fields.end());
        schema->allow_extra_entries = payload.allow_extra_entries;
        schema->extra_entry_type    = payload.extra_entry_type;
        schema->extra_entry_field   = payload.extra_entry_field;
        schema->validators          = payload.validators;
        tagged_alternatives.emplace(tag, std::move(schema));
    }

    return Field{name, Type::tagged(discriminator, std::move(tagged_alternatives))};
}

inline Field Field::Map(const std::string& name, const Field& entry_field)
{
    if (!entry_field.m_unnamed)
        throw Error("A map entry field must be created with nullptr as its name");
    if (entry_field.m_default_value.has_value() || entry_field.m_optional)
        throw Error("An unnamed field cannot have a default or be optional");
    if (!has_scalar_leaves_only(entry_field.m_type))
        throw Error("A constrained map entry must contain scalar values or arrays");

    return Field{name, Type::table(make_open_table_schema(entry_field))};
}

inline std::string child_parameter_path(std::string_view parent, std::string_view child)
{
    if (parent.empty()) return std::string{child};
    return std::string{parent} + "." + std::string{child};
}

inline void validate_type_definition(const Type& type, std::string_view path);

inline void validate_field_definition(const Field& field,
                                      std::string_view path,
                                      bool             allow_unnamed)
{
    const std::string field_path =
        field.m_unnamed ? std::string{path} : child_parameter_path(path, field.m_name);

    if (field.m_unnamed)
    {
        if (!allow_unnamed)
            throw Error("Schema field '" + field_path + "' must have a name");
        if (!field.m_name.empty())
            throw Error("An unnamed schema field cannot also have a name");
        if (field.m_default_value.has_value() || field.m_optional)
            throw Error("An unnamed field cannot have a default or be optional");
        if (!has_scalar_leaves_only(field.m_type))
            throw Error("Unnamed fields are only valid for scalar map entries or array elements");
    }
    else if (field.m_name.empty())
    {
        throw Error("Schema field names cannot be empty");
    }

    const auto leaf_kind = scalar_leaf_kind(field.m_type);
    const auto check_bound = [&](const std::optional<Scalar>& bound,
                                 std::string_view                 bound_name) {
        if (!bound.has_value()) return;
        if (!leaf_kind.has_value() || !is_numeric_kind(*leaf_kind))
        {
            throw Error("Schema field '" + field_path + "' has a " + std::string{bound_name} +
                        " bound but is not numeric");
        }

        if (!is_same_kind(*leaf_kind, raw_single_to_kind(*bound)))
        {
            throw Error("Schema field '" + field_path + "' has a " + std::string{bound_name} +
                        " bound with the wrong scalar type");
        }
    };

    check_bound(field.m_min, "minimum");
    check_bound(field.m_max, "maximum");

    if (field.m_min_elements.has_value())
    {
        if (!field.m_type.holds<ArrayType>())
            throw Error("Schema field '" + field_path + "' has a minimum array length constraint");
        if (field.m_min_elements.value() < 0)
            throw Error("Schema field '" + field_path + "' has a negative minimum array length");
    }

    if (field.m_max_elements.has_value())
    {
        if (!field.m_type.holds<ArrayType>())
            throw Error("Schema field '" + field_path + "' has a maximum array length constraint");
        if (field.m_max_elements.value() < 0)
            throw Error("Schema field '" + field_path + "' has a negative maximum array length");
    }

    if (field.m_min_elements.has_value() && field.m_max_elements.has_value() &&
        field.m_min_elements.value() > field.m_max_elements.value())
    {
        throw Error("Schema field '" + field_path +
                    "' has a minimum length greater than its maximum length");
    }

    if (field.m_allowed_values.has_value())
    {
        if (!leaf_kind.has_value())
            throw Error("Schema field '" + field_path + "' has allowed values but is not scalar");

        for (const auto& allowed : field.m_allowed_values.value())
        {
            if (!is_same_kind(*leaf_kind, raw_single_to_kind(allowed)))
                throw Error("Schema field '" + field_path +
                            "' has an allowed value with the wrong scalar type");
        }
    }

    validate_type_definition(field.m_type, field_path);

    if (field.m_array_element_field)
    {
        if (!field.m_type.holds<ArrayType>())
            throw Error("Schema field '" + field_path +
                        "' has an array element field but is not an array");
        validate_field_definition(*field.m_array_element_field,
                                  field_path + " <array element>",
                                  true);
    }

    if (field.m_default_value.has_value())
    {
        validate_value_against_field(
            field, field.m_default_value.value(), field_path + " (default)");
    }
}

inline void validate_schema_definition(const Schema& schema, std::string_view path)
{
    std::unordered_set<std::string> names;

    for (const auto& validator : schema.validators)
    {
        if (!validator)
            throw Error("Schema at '" + std::string{path} + "' has an empty validator");
    }

    for (const auto& field : schema.fields)
    {
        if (!names.insert(field.m_name).second)
        {
            throw Error("Schema has duplicate field '" +
                        child_parameter_path(path, field.m_name) + "'");
        }

        validate_field_definition(field, path, false);
    }

    if (!schema.allow_extra_entries &&
        (schema.extra_entry_type.has_value() || schema.extra_entry_field.has_value()))
    {
        throw Error("Schema at '" + std::string{path} +
                    "' has an entry specification but does not allow extra entries");
    }

    if (schema.extra_entry_field.has_value())
    {
        validate_field_definition(*schema.extra_entry_field,
                                  child_parameter_path(path, "<map entry>"),
                                  true);
    }
    else if (schema.extra_entry_type.has_value())
    {
        validate_type_definition(schema.extra_entry_type.value(),
                                 child_parameter_path(path, "<map entry>"));
    }
}

inline void validate_type_definition(const Type& type, std::string_view path)
{
    type.visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;

        if constexpr (std::is_same_v<T, ArrayType>)
        {
            validate_type_definition(*value.element_type, path);
        }
        else if constexpr (std::is_same_v<T, TableType>)
        {
            validate_schema_definition(*value.schema, path);
        }
        else if constexpr (std::is_same_v<T, TaggedTableType>)
        {
            for (const auto& tag : sorted_names(value.alternatives))
            {
                validate_schema_definition(
                    *value.alternatives.at(tag), child_parameter_path(path, tag));
            }
        }
    });
}

inline void Schema::validate() const
{
    validate_schema_definition(*this, "");
}

}  // namespace tiny_schema
