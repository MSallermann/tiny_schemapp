// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once
#include "schema_definition.hpp"
#include "value_core.hpp"
#include "config.hpp"

namespace tiny_schema
{

/** @brief Version of the table representation produced by export_schema(). */
inline constexpr std::int64_t exported_schema_format_version = 2;

/**
 * @brief Builds an independent schema for the exported declaration format.
 * Checks structural types and versions, not default/type compatibility or reference
 * resolution in the described schema. Each call owns a fresh graph; ordinary Schema
 * copies still share nested pointers.
 */
inline Schema exported_schema_schema()
{
    // Any preserves nonfinite defaults, but the Scalar encoding must never carry a container.
    // A structural validator enforces that distinction without imposing numeric constraints.
    Schema scalar_default{Field::Any("value")};
    scalar_default.add_validator(
        [](const Config& config)
        {
            if (!config.at("value").holds<Scalar>())
                throw Error(
                    "Scalar default encoding requires 'value' to be a scalar "
                    "(string, bool, int or float), not an array or table");
        });
    Schema field{Field::String("name"),
                 Field::Table("type", Schema::ref("type")),
                 Field::Bool("unnamed"),
                 Field::Bool("optional"),
                 Field::String("label").optional(),
                 Field::String("description").optional(),
                 Field::Table("default_value", Schema::ref("default_value")).optional(),
                 Field::Number("min").optional(),
                 Field::Number("max").optional(),
                 Field::Bool("min_exclusive").optional(),
                 Field::Bool("max_exclusive").optional(),
                 Field::Int("min_elements").min(0).optional(),
                 Field::Int("max_elements").min(0).optional(),
                 Field::Scalar("allowed_values").array().optional(),
                 Field::Table("array_element_field", Schema::self).optional()};

    return Schema::Definitions(
        "schema",
        {{"schema",
          Schema{
              Field::Int("format_version").allowed_values({Scalar{exported_schema_format_version}}),
              Field::Array("fields", Schema::ref("field")), Field::Bool("allow_extra_entries"),
              Field::Table("tagged", Schema::ref("tagged")).optional(),
              Field::Table("extra_entry_type", Schema::ref("type")).optional(),
              Field::Table("extra_entry_field", Schema::ref("field")).optional(),
              Field::Map("definitions", Schema::ref("schema")).optional()}},
         {"field", std::move(field)},
         {"default_value",
          Schema::Tagged("kind",
                         {{"Null", Schema{}},
                          {"Scalar", std::move(scalar_default)},
                          {"Array", Schema{Field::Array("items", Schema::ref("default_value"))}},
                          {"Table", Schema{Field::Map("entries", Schema::ref("default_value"))}}})},
         {"tagged", Schema{Field::String("discriminator"),
                           Field::Map("alternatives", Schema::ref("schema"))}},
         {"type",
          Schema::Tagged(
              "kind",
              {{"Float", Schema{}},
               {"Int", Schema{}},
               {"Bool", Schema{}},
               {"String", Schema{}},
               {"Any", Schema{}},
               {"Scalar", Schema{Field::String("kinds").array().min_elements(1).allowed_values(
                              {"Float", "Int", "Bool", "String"})}},
               {"Self", Schema{}},
               {"Ref", Schema{Field::String("name")}},
               {"Array",
                Schema{Field::Table("element_type", Schema::ref("type")),
                       Field::Bool("rectangular"), Field::Int("exact_elements").min(0).optional()}},
               {"Table", Schema{Field::Table("schema", Schema::ref("schema"))}},
               {"TaggedTable", Schema{Field::Table("tagged", Schema::ref("tagged"))}}})}});
}

namespace detail
{
/** @internal @brief Encodes defaults without null literals, including in arrays and tables. */
inline TableValue export_default_value(const Value& value)
{
    TableValue result;
    if (value.holds<Null>())
        result.emplace("kind", Scalar{std::string{"Null"}});
    else if (value.holds<Scalar>())
    {
        result.emplace("kind", Scalar{std::string{"Scalar"}});
        result.emplace("value", value);
    }
    else if (value.holds<ArrayValue>())
    {
        result.emplace("kind", Scalar{std::string{"Array"}});
        ArrayValue items;
        items.reserve(value.get<ArrayValue>().size());
        for (const auto& item : value.get<ArrayValue>())
            items.emplace_back(export_default_value(item));
        result.emplace("items", std::move(items));
    }
    else
    {
        result.emplace("kind", Scalar{std::string{"Table"}});
        TableValue entries;
        entries.reserve(value.get<TableValue>().size());
        for (const auto& [name, entry] : value.get<TableValue>())
            entries.emplace(name, export_default_value(entry));
        result.emplace("entries", std::move(entries));
    }
    return result;
}

/** @internal @brief Tracks every owning declaration kind during export. */
struct ExportTraversal
{
    std::unordered_set<const Schema*> schemas;
    std::unordered_set<const Type*> types;
    std::unordered_set<const Field*> fields;
};

/** @internal @brief Exports a graph while rejecting cycles and null declaration pointers. */
inline TableValue export_schema_impl(const Schema& schema, ExportTraversal& active)
{
    const ActiveDeclaration schema_guard(
        active.schemas, schema,
        "Cannot export a cycle through concrete schema pointers; use Schema::self "
        "or Schema::ref for recursive declarations");
    const auto export_tagged = [&](const TaggedTableType& tagged)
    {
        TableValue alternatives;
        alternatives.reserve(tagged.alternatives.size());
        for (const auto& [tag, alternative] : tagged.alternatives)
        {
            if (!alternative)
                throw Error("Tagged alternative '" + tag + "' needs a non-null schema");
            alternatives.emplace(tag, export_schema_impl(*alternative, active));
        }
        TableValue result;
        result.reserve(2);
        result.emplace("discriminator", Scalar{tagged.discriminator});
        result.emplace("alternatives", std::move(alternatives));
        return result;
    };

    const auto export_type = [&](const auto& self, const Type& type) -> TableValue
    {
        const ActiveDeclaration type_guard(
            active.types, type,
            "Cannot export an owning pointer cycle through array element types");
        return type.visit(
            [&](const auto& descriptor) -> TableValue
            {
                using T = std::decay_t<decltype(descriptor)>;
                TableValue result;
                result.reserve(4);
                if constexpr (std::is_same_v<T, SingleType>)
                {
                    result.emplace("kind", Scalar{std::visit([](const auto& kind)
                                                             { return std::string{kind.name}; },
                                                             descriptor.kind)});
                }
                else if constexpr (std::is_same_v<T, AnyType>)
                {
                    result.emplace("kind", Scalar{std::string{"Any"}});
                }
                else if constexpr (std::is_same_v<T, ScalarType>)
                {
                    result.emplace("kind", Scalar{std::string{"Scalar"}});
                    ArrayValue kinds;
                    for (const auto& kind : detail::scalar_kinds)
                        if (descriptor.accepts(kind))
                            kinds.emplace_back(Scalar{std::visit(
                                [](const auto& tag) { return std::string{tag.name}; }, kind)});
                    result.emplace("kinds", std::move(kinds));
                }
                else if constexpr (std::is_same_v<T, ArrayType>)
                {
                    if (!descriptor.element_type)
                        throw Error("An array needs a non-null element type");
                    result.emplace("kind", Scalar{std::string{"Array"}});
                    result.emplace("element_type", self(self, *descriptor.element_type));
                    result.emplace("rectangular", Scalar{descriptor.rectangular});
                    if (descriptor.exact_elements)
                    {
                        if (*descriptor.exact_elements >
                            static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()))
                            throw Error("Array extent is too large to export as an integer");
                        result.emplace(
                            "exact_elements",
                            Scalar{static_cast<std::int64_t>(*descriptor.exact_elements)});
                    }
                }
                else if constexpr (std::is_same_v<T, TableType>)
                {
                    if (!descriptor.schema)
                        throw Error("A table schema cannot be null");
                    result.emplace("kind", Scalar{std::string{"Table"}});
                    result.emplace("schema", export_schema_impl(*descriptor.schema, active));
                }
                else if constexpr (std::is_same_v<T, RefType>)
                {
                    result.emplace("kind", Scalar{std::string{descriptor.name ? "Ref" : "Self"}});
                    if (descriptor.name)
                        result.emplace("name", Scalar{*descriptor.name});
                }
                else
                {
                    result.emplace("kind", Scalar{std::string{"TaggedTable"}});
                    result.emplace("tagged", export_tagged(descriptor));
                }
                return result;
            });
    };

    const auto export_field = [&](const auto& self, const Field& field) -> TableValue
    {
        const ActiveDeclaration field_guard(
            active.fields, field,
            "Cannot export an owning pointer cycle through array element fields");
        TableValue result;
        result.reserve(15);
        result.emplace("name", Scalar{field.m_name});
        result.emplace("type", export_type(export_type, field.m_type));
        result.emplace("unnamed", Scalar{field.m_unnamed});
        result.emplace("optional", Scalar{field.m_optional});
        if (field.m_label)
            result.emplace("label", Scalar{*field.m_label});
        if (field.m_description)
            result.emplace("description", Scalar{*field.m_description});
        if (field.m_default_value)
            result.emplace("default_value", export_default_value(*field.m_default_value));
        if (field.m_min)
        {
            result.emplace("min", *field.m_min);
            result.emplace("min_exclusive", Scalar{field.m_min_exclusive});
        }
        if (field.m_max)
        {
            result.emplace("max", *field.m_max);
            result.emplace("max_exclusive", Scalar{field.m_max_exclusive});
        }
        if (field.m_min_elements)
            result.emplace("min_elements", Scalar{std::int64_t{*field.m_min_elements}});
        if (field.m_max_elements)
            result.emplace("max_elements", Scalar{std::int64_t{*field.m_max_elements}});
        if (field.m_allowed_values)
        {
            ArrayValue allowed;
            allowed.reserve(field.m_allowed_values->size());
            for (const auto& value : *field.m_allowed_values) allowed.emplace_back(value);
            result.emplace("allowed_values", std::move(allowed));
        }
        if (field.m_array_element_field)
            result.emplace("array_element_field", self(self, *field.m_array_element_field));
        return result;
    };

    ArrayValue fields;
    fields.reserve(schema.fields.size());
    for (const auto& field : schema.fields) fields.emplace_back(export_field(export_field, field));

    // Runtime validator callbacks have no portable Value representation.
    TableValue result;
    result.reserve(6);
    result.emplace("format_version", Scalar{exported_schema_format_version});
    result.emplace("fields", std::move(fields));
    result.emplace("allow_extra_entries", Scalar{schema.allow_extra_entries});
    if (schema.tagged)
        result.emplace("tagged", export_tagged(*schema.tagged));
    if (schema.extra_entry_type)
        result.emplace("extra_entry_type", export_type(export_type, *schema.extra_entry_type));
    if (schema.extra_entry_field)
        result.emplace("extra_entry_field", export_field(export_field, *schema.extra_entry_field));
    if (!schema.definitions.empty())
    {
        TableValue definitions;
        definitions.reserve(schema.definitions.size());
        for (const auto& [name, definition] : schema.definitions)
        {
            if (!definition)
                throw Error("Schema definition '" + name + "' needs a non-null schema");
            definitions.emplace(name, export_schema_impl(*definition, active));
        }
        result.emplace("definitions", std::move(definitions));
    }
    return result;
}
}  // namespace detail

/**
 * @brief Copies declarations, constraints, and metadata into a versioned value table.
 * Does not validate the source or run/export runtime callbacks. References remain
 * symbolic. Defaults use tagged value trees so nulls survive TOML serialization.
 * Call schema.validate() separately when exporting an unchecked declaration.
 * @throws Error For null declaration pointers or cycles through owning schema, type,
 * or element-field pointers. Express recursion with Schema::self or Schema::ref
 * so its exported representation stays finite.
 */
inline TableValue export_schema(const Schema& schema)
{
    detail::ExportTraversal active;
    return detail::export_schema_impl(schema, active);
}

}  // namespace tiny_schema
