// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Table and tagged schema declarations, validators, and schema consistency checks.
 */
#include "validation.hpp"

namespace tiny_schema
{
struct Config;

struct Schema
{
    // Closed schemas reject keys not listed in fields. Map fields internally use an
    // open schema whose extra entry type/field validates every arbitrary key against the same
    // value specification.
    std::vector<Field> fields;
    // Select a schema for this table, without introducing a containing field.
    std::optional<TaggedTableType> tagged;

    bool allow_extra_entries = false;
    std::optional<Type> extra_entry_type = std::nullopt;
    std::optional<Field> extra_entry_field = std::nullopt;
    // Validators see normalized values after defaults and nested validation.
    std::vector<std::function<void(const Config&)>> validators;

    Schema() = default;
    Schema(std::initializer_list<Field> init) : fields(init) {}

    Schema& add_validator(std::function<void(const Config&)> validator)
    {
        if (!validator)
            throw Error("A schema validator cannot be empty");
        validators.push_back(std::move(validator));
        return *this;
    }

    static Schema Tagged(const std::string& discriminator,
                         const std::unordered_map<std::string, Schema>& alternatives);

    Schema& add_case(const std::string& tag, const Schema& schema);

    void validate() const;

    std::unordered_set<std::string> known_names() const
    {
        std::unordered_set<std::string> known_names;

        for (const auto& desc : fields)
        {
            known_names.insert(desc.m_name);
        }
        if (tagged)
        {
            known_names.insert(tagged->discriminator);
            for (const auto& [tag, alternative] : tagged->alternatives)
            {
                const auto names = alternative->known_names();
                known_names.insert(names.begin(), names.end());
            }
        }
        return known_names;
    }
};

namespace detail
{
/** @internal @brief Represents arbitrary map keys using a schema with one extra-entry type. */
inline std::shared_ptr<Schema> make_open_table_schema(const Type& value_type)
{
    auto res = std::make_shared<Schema>();
    res->allow_extra_entries = true;
    res->extra_entry_type = value_type;
    return res;
}

/** @internal @brief Represents constrained map values using an unnamed entry field. */
inline std::shared_ptr<Schema> make_open_table_schema(const Field& entry_field)
{
    if (!entry_field.m_unnamed)
        throw Error("A map entry field must be created with `no_name` as its name");

    auto res = std::make_shared<Schema>();
    res->allow_extra_entries = true;
    res->extra_entry_field = entry_field;
    return res;
}

}  // namespace detail

inline Schema& Schema::add_case(const std::string& tag, const Schema& payload)
{
    if (!tagged)
        throw Error("Cannot add a case to a non-tagged schema");
    if (tag.empty())
        throw Error("A tagged table alternative cannot have an empty tag");
    if (tagged->alternatives.contains(tag))
        throw Error("Tagged schema already contains case '" + tag + "'");
    if (payload.tagged)
        throw Error("A tagged alternative must be a field-based schema");
    if (payload.known_names().contains(tagged->discriminator))
        throw Error("Tagged table payload must not declare '" + tagged->discriminator + "'");

    auto alternative = std::make_shared<Schema>(payload);
    alternative->fields.insert(alternative->fields.begin(), Field::String(tagged->discriminator)
                                                                .allowed_values({Scalar{tag}})
                                                                .default_value(Scalar{tag}));
    tagged->alternatives.emplace(tag, std::move(alternative));
    return *this;
}

inline Schema Schema::Tagged(const std::string& discriminator,
                             const std::unordered_map<std::string, Schema>& alternatives)
{
    if (discriminator.empty())
        throw Error("A tagged table discriminator cannot be empty");
    if (alternatives.empty())
        throw Error("A tagged table needs at least one alternative");

    Schema result;
    result.tagged = TaggedTableType{discriminator, {}};
    result.tagged->alternatives.reserve(alternatives.size());
    for (const auto& [tag, payload] : alternatives) result.add_case(tag, payload);
    return result;
}

inline Field Field::Tagged(const std::string& name, const std::string& discriminator,
                           const std::unordered_map<std::string, Schema>& alternatives)
{
    return Field::Table(name, Schema::Tagged(discriminator, alternatives));
}

inline Field Field::Map(const std::string& name, const Field& entry_field)
{
    if (!entry_field.m_unnamed)
        throw Error("A map entry field must be created with `no_name` as its name");
    if (entry_field.m_default_value.has_value() || entry_field.m_optional)
        throw Error("An unnamed field cannot have a default or be optional");
    if (!detail::scalar_leaf_kind(entry_field.m_type))
        throw Error("A constrained map entry must contain scalar values or arrays");

    return Field{name, Type::table(detail::make_open_table_schema(entry_field))};
}

namespace detail
{
/** @internal @brief Checks nested schema declarations before any values are normalized. */
inline void validate_type_definition(const Type& type, std::string_view path);

/** @internal @brief Checks field constraints, element declarations, and defaults for consistency.
 */
inline void validate_field_definition(const Field& field, std::string_view path, bool allow_unnamed)
{
    const std::string field_path =
        field.m_unnamed ? std::string{path} : child_parameter_path(path, field.m_name);

    const auto leaf_kind = scalar_leaf_kind(field.m_type);
    if (field.m_unnamed)
    {
        if (!allow_unnamed)
            throw Error("Schema field '" + field_path + "' must have a name");
        if (!field.m_name.empty())
            throw Error("An unnamed schema field cannot also have a name");
        if (field.m_default_value.has_value() || field.m_optional)
            throw Error("An unnamed field cannot have a default or be optional");
        if (!leaf_kind)
            throw Error("Unnamed fields are only valid for scalar map entries or array elements");
    }
    else if (field.m_name.empty())
    {
        throw Error("Schema field names cannot be empty");
    }

    const auto check_bound = [&](const std::optional<Scalar>& bound, std::string_view bound_name)
    {
        if (!bound.has_value())
            return;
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
        validate_field_definition(*field.m_array_element_field, field_path + " <array element>",
                                  true);
    }

    if (field.m_default_value.has_value())
    {
        normalize_value<false>(*field.m_default_value, field.m_type, field_path + " (default)",
                               &field);
    }
}

/** @internal @brief Checks table keys, validators, and alternative or map declarations. */
inline void validate_schema_definition(const Schema& schema, std::string_view path)
{
    std::unordered_set<std::string> names;
    names.reserve(schema.fields.size());

    for (const auto& validator : schema.validators)
    {
        if (!validator)
            throw Error("Schema at '" + std::string{path} + "' has an empty validator");
    }

    if (schema.tagged)
    {
        if (!schema.fields.empty() || schema.allow_extra_entries ||
            schema.extra_entry_type.has_value() || schema.extra_entry_field.has_value())
            throw Error("Tagged schema at '" + std::string{path} +
                        "' must define fields and extra-entry rules in its alternatives");
        validate_type_definition(
            Type::tagged(schema.tagged->discriminator, schema.tagged->alternatives), path);
        return;
    }

    for (const auto& field : schema.fields)
    {
        if (!names.insert(field.m_name).second)
        {
            throw Error("Schema has duplicate field '" + child_parameter_path(path, field.m_name) +
                        "'");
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
                                  child_parameter_path(path, "<map entry>"), true);
    }
    else if (schema.extra_entry_type.has_value())
    {
        validate_type_definition(schema.extra_entry_type.value(),
                                 child_parameter_path(path, "<map entry>"));
    }
}

inline void validate_type_definition(const Type& type, std::string_view path)
{
    type.visit(
        [&](const auto& value)
        {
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
                    validate_schema_definition(*value.alternatives.at(tag),
                                               child_parameter_path(path, tag));
                }
            }
        });
}

}  // namespace detail

inline void Schema::validate() const
{
    detail::validate_schema_definition(*this, "");
}

}  // namespace tiny_schema
