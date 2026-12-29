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

/**
 * @brief An explicit table contract: fields, absence rules, and cross-field checks.
 *
 * A field-based schema is closed by default. Schema::Tagged selects a complete
 * payload schema using a discriminator in the same table. Config applies these
 * declarations to values; validate() only checks the declaration itself.
 * Copies duplicate fields and callbacks but share nested schema/type pointers.
 */
struct Schema
{
    /// Named fields in normalization order; names must be nonempty and unique.
    std::vector<Field> fields;
    /// Alternative schemas for this table; mutually exclusive with fields and extra-entry rules.
    std::optional<TaggedTableType> tagged;

    /// Retain undeclared entries when true; otherwise reject them.
    bool allow_extra_entries = false;
    /// Type checked for every extra entry when permitted and no extra_entry_field is set.
    std::optional<Type> extra_entry_type = std::nullopt;
    /// Unnamed constrained entry specification; takes precedence over extra_entry_type.
    std::optional<Field> extra_entry_field = std::nullopt;
    /// Owned callbacks run in order after normalization; prefer add_validator() to append one.
    std::vector<std::function<void(const Config&)>> validators;

    /** @brief Creates a closed schema with no fields; only an empty table is accepted. */
    Schema() = default;
    /**
     * @brief Creates a closed table schema from explicit field declarations.
     * @param init Named fields, copied in their normalization order.
     * Definition checks occur in validate() or when Config uses the schema.
     * Example: Schema{Field::Int("steps").min(0), Field::Bool("enabled").default_value(true)}.
     */
    Schema(std::initializer_list<Field> init) : fields(init) {}

    /**
     * @brief Appends a cross-field check to run on normalized table values.
     * @param validator Copyable callable accepting const Config&. Return normally
     *                  to accept; throw an exception to reject. Stored by value.
     * @return This schema, for chaining.
     * @throws Error If validator is empty. During Config normalization, callback
     *               failures join the validation report with their table path and causes.
     * Callbacks see defaults and validated children and run in registration order.
     * A table with invalid fields or children skips its callbacks. Otherwise all
     * callbacks run, including those after a failing callback on the same table.
     * They must not retain Config references and must tolerate separate validation
     * operations, such as a later binding conversion, invoking them again.
     * @code
     * Schema interval{Field::Int("start"), Field::Int("end")};
     * interval.add_validator([](const Config& config) {
     *     if (config.get<int>("start") >= config.get<int>("end"))
     *         throw Error("start must be less than end");
     * });
     * @endcode
     */
    Schema& add_validator(std::function<void(const Config&)> validator)
    {
        if (!validator)
            throw Error("A schema validator cannot be empty");
        validators.push_back(std::move(validator));
        return *this;
    }

    /**
     * @brief Creates a table schema selected by a string discriminator in its input.
     * @param discriminator Nonempty key naming the selector, for example "kind".
     * @param alternatives Nonempty mapping of nonempty tags to field-based payload
     *                     schemas. Payloads must not declare the discriminator key.
     * @return A tagged schema owning a copy of each payload with its discriminator
     *         field inserted and constrained to the corresponding tag.
     * @throws Error For empty names/alternatives, tagged payloads, or discriminator conflicts.
     * The input must contain the discriminator for dispatch; the inserted field's
     * default does not choose a case when the selector is missing. To nest the
     * result, use Field::Table or Field::Tagged.
     */
    static Schema Tagged(const std::string& discriminator,
                         const std::unordered_map<std::string, Schema>& alternatives);

    /**
     * @brief Adds another payload to an existing tagged schema.
     * @param tag Nonempty discriminator value that is not already registered.
     * @param schema Field-based payload schema without the discriminator key.
     * @return This schema; copies the payload and inserts its discriminator field.
     * @throws Error For a non-tagged target, empty/duplicate tag, tagged payload,
     *               or discriminator conflict. Use validate() for full definition checks.
     */
    Schema& add_case(const std::string& tag, const Schema& schema);

    /**
     * @brief Checks whether this schema's declarations can be used consistently.
     * @throws Error For invalid names, duplicate keys, incompatible constraints,
     *               malformed entry rules, empty validators, or invalid default shapes/scalars.
     * Recurses into nested schema definitions. It does not normalize a table or run
     * cross-field validators. Table defaults receive their child-schema validation
     * when applied to a Config. Config construction calls this check automatically.
     */
    void validate() const;

    /**
     * @brief Collects declared keys at this table level for introspection.
     * @return An owning, unordered set of names. A tagged schema includes its
     *         discriminator and the union of keys from all alternatives.
     * Does not descend through ordinary child fields or enumerate arbitrary map keys.
     * A name returned for a tagged alternative is not necessarily valid in every case.
     */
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
        ValidationErrors errors{false};
        normalize_value<false>(*field.m_default_value, field.m_type, field_path + " (default)",
                               errors, &field);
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
