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
 * Use deep_copy() to edit nested declarations independently of the original.
 */
struct Schema
{
    /**
     * @brief Refers to the schema containing a Field::Table or Field::Array declaration.
     * The marker owns no schema. Copies resolve it against themselves, and explicit
     * nested schemas (including tagged payloads) establish their own scope.
     */
    inline static constexpr RefType self{};

    /** @brief Refers to a named table definition without creating an ownership cycle. */
    static RefType ref(std::string name)
    {
        if (name.empty())
            throw Error("A schema reference needs a nonempty name");
        return RefType{std::move(name)};
    }

    /**
     * @brief Builds a reusable, self-contained collection of mutually recursive definitions.
     * @param root Name of the definition used for the outer table.
     * @param definitions Named schemas; forward references use Schema::ref(name).
     * The collection owns its definitions. Copies/moves keep references valid.
     * Nested collections establish independent namespaces; ordinary child schemas inherit one.
     * Missing references and nonterminating recursion are checked by validate() and Config.
     */
    static Schema Definitions(const std::string& root,
                              std::unordered_map<std::string, Schema> definitions);

    /**
     * @brief Selects another root from this collection, retaining its reference namespace.
     * Returns a schema copy suitable for Config or bind<T>(schema). A selected
     * definition with its own collection keeps that inner namespace instead.
     * @throws Error If the name does not exist in this collection.
     */
    Schema definition(const std::string& name) const;

    /**
     * @brief Copies the complete declaration graph into independent owned storage.
     * @return A schema with detached nested schemas, array types, element fields,
     *         tagged alternatives, and named definitions. Repeated shared pointers
     *         still share one cloned pointee within the result.
     * Defaults and metadata are copied. Self and named references remain symbolic
     * and resolve within the copied schema and its namespaces as usual.
     * Validators are copied as std::function objects, without being invoked;
     * pointers and references captured by them retain their normal copy semantics.
     * No schema validation or default expansion is performed.
     * @throws Error For a cycle through owning pointers. Express recursion using
     *               Schema::self or Schema::ref(), which do not create ownership cycles.
     */
    Schema deep_copy() const;

    /// Named fields in normalization order; names must be nonempty and unique.
    std::vector<Field> fields;
    /// Alternative schemas for this table; mutually exclusive with fields and extra-entry rules.
    std::optional<TaggedTableType> tagged;

    /// Named definitions visible throughout this collection, including its ordinary children.
    std::unordered_map<std::string, std::shared_ptr<Schema>> definitions;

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
     *               malformed entry rules, empty validators, invalid default shapes/scalars,
     *               unavoidable self recursion, or nonterminating default expansion.
     * Recurses into nested schema definitions. It does not normalize a table or run
     * cross-field validators. Table default expansion is checked for termination;
     * their child values receive full validation when applied to a Config.
     * Config construction calls this check before processing input values.
     */
    void validate() const;

    /**
     * @brief Collects declared keys at this table level for introspection.
     * @return An owning, unordered set of names. A tagged schema includes its
     *         discriminator and the union of keys from all alternatives.
     * Does not descend through ordinary child fields or enumerate arbitrary map keys.
     * A name returned for a tagged alternative is not necessarily valid in every case.
     * @throws Error For null alternatives or a cycle in tagged alternatives.
     */
    std::unordered_set<std::string> known_names() const
    {
        std::unordered_set<std::string> known_names;

        // Schemas expose mutable shared declarations. Track the active path to reject cycles
        // while still allowing different branches to reuse the same alternative schema.
        std::unordered_set<const Schema*> active;
        auto collect = [&](const Schema& schema, auto&& recurse) -> void
        {
            detail::ActiveDeclaration guard(
                active, schema, "Schema::known_names() found a cycle in tagged alternatives");
            for (const auto& desc : schema.fields) known_names.insert(desc.m_name);
            if (!schema.tagged)
                return;
            known_names.insert(schema.tagged->discriminator);
            for (const auto& [tag, alternative] : schema.tagged->alternatives)
            {
                // Public declaration mutation can leave an alternative without a schema.
                if (!alternative)
                    throw Error("Tagged alternative '" + tag + "' needs a non-null schema");
                recurse(*alternative, recurse);
            }
        };
        collect(*this, collect);
        return known_names;
    }
};

// Copying the schema needs its complete definition; keep value_core.hpp independent.
inline Type Type::table(const Schema& schema)
{
    return Type{TableType{std::make_shared<Schema>(schema)}};
}

namespace detail
{
/** @internal @brief Detaches declaration pointers while preserving shared subgraphs. */
struct SchemaCopier
{
    std::unordered_map<const Schema*, std::shared_ptr<Schema>> schemas;
    std::unordered_map<const Type*, std::shared_ptr<Type>> types;
    std::unordered_map<const Field*, std::shared_ptr<Field>> fields;

    template <typename T>
    std::shared_ptr<T> copy_pointer(const std::shared_ptr<T>& source,
                                    std::unordered_map<const T*, std::shared_ptr<T>>& copies)
    {
        if (!source)
            return {};
        // A null entry marks a node still being copied. Reject owning cycles
        // before constructing one in the result, including on an exception path.
        const auto [found, inserted] = copies.try_emplace(source.get());
        if (!inserted)
        {
            if (!found->second)
                throw Error(
                    "Schema::deep_copy() cannot copy an owning pointer cycle; "
                    "use Schema::self or Schema::ref() for recursion");
            return found->second;
        }
        auto result = std::make_shared<T>(*source);
        detach(*result);
        // Recursive calls can rehash copies, so do not reuse the iterator above.
        copies.at(source.get()) = result;
        return result;
    }

    void detach(TaggedTableType& tagged)
    {
        for (auto& [tag, schema] : tagged.alternatives) schema = copy_pointer(schema, schemas);
    }

    void detach(Type& type)
    {
        std::visit(
            [this](auto& descriptor)
            {
                using Descriptor = std::remove_cvref_t<decltype(descriptor)>;
                if constexpr (std::same_as<Descriptor, ArrayType>)
                    descriptor.element_type = copy_pointer(descriptor.element_type, types);
                else if constexpr (std::same_as<Descriptor, TableType>)
                    descriptor.schema = copy_pointer(descriptor.schema, schemas);
                else if constexpr (std::same_as<Descriptor, TaggedTableType>)
                    detach(descriptor);
            },
            type.value_);
    }

    void detach(Field& field)
    {
        detach(field.m_type);
        field.m_array_element_field = copy_pointer(field.m_array_element_field, fields);
    }

    void detach(Schema& schema)
    {
        for (auto& field : schema.fields) detach(field);
        if (schema.tagged)
            detach(*schema.tagged);
        for (auto& [name, definition] : schema.definitions)
            definition = copy_pointer(definition, schemas);
        if (schema.extra_entry_type)
            detach(*schema.extra_entry_type);
        if (schema.extra_entry_field)
            detach(*schema.extra_entry_field);
    }
};

inline const Schema* definition_scope(const Schema& schema, const Schema* inherited)
{
    return schema.definitions.empty() ? inherited : &schema;
}

inline const Schema& resolve_reference(const RefType& reference, const Schema* owner,
                                       const Schema* scope, std::string_view path)
{
    if (!reference.name)
    {
        if (owner)
            return *owner;
        throw Error("Schema::self needs a containing schema at '" + std::string{path} + "'");
    }
    if (scope)
    {
        const auto found = scope->definitions.find(*reference.name);
        if (found != scope->definitions.end() && found->second)
            return *found->second;
    }
    throw Error("Unknown schema reference '" + *reference.name + "' at '" + std::string{path} +
                "'");
}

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

inline Schema Schema::deep_copy() const
{
    detail::SchemaCopier copier;
    copier.schemas.emplace(this, nullptr);
    Schema result = *this;
    copier.detach(result);
    return result;
}

inline Schema Schema::definition(const std::string& name) const
{
    auto result = detail::resolve_reference(ref(name), this, this, "");
    if (result.definitions.empty())
        result.definitions = definitions;
    return result;
}

inline Schema Schema::Definitions(const std::string& root,
                                  std::unordered_map<std::string, Schema> definitions)
{
    const auto selected = definitions.find(root);
    if (selected == definitions.end())
        throw Error("Unknown root schema definition '" + root + "'");
    Schema result = selected->second;
    if (!result.definitions.empty())
        throw Error("The root definition already owns a definitions collection");
    for (auto& [name, definition] : definitions)
    {
        if (name.empty())
            throw Error("Schema definition names cannot be empty");
        result.definitions.emplace(name, std::make_shared<Schema>(std::move(definition)));
    }
    return result;
}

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

inline Field& Field::default_empty()
{
    if (m_type.holds<ArrayType>())
        return default_value(Value{ArrayValue{}});
    // An empty table has no discriminator, so it cannot select a tagged branch.
    if (m_type.holds<TaggedTableType>() ||
        (m_type.holds<TableType>() && m_type.get<TableType>().schema &&
         m_type.get<TableType>().schema->tagged))
        throw Error("Field '" + m_name +
                    "': a tagged table needs an explicit default containing "
                    "its discriminator; default_empty() cannot select a case");
    // References need the surrounding definition scope; their defaults are checked by Config.
    if (m_type.holds<TableType>() || m_type.holds<RefType>())
        return default_value(Value{TableValue{}});
    throw Error("Field '" + m_name + "': default_empty() requires an array or table field");
}

inline Field Field::Map(const std::string& name, const Field& entry_field)
{
    if (!entry_field.m_unnamed)
        throw Error("A map entry field must be created with `no_name` as its name");
    if (entry_field.m_default_value.has_value() || entry_field.m_optional)
        throw Error("An unnamed field cannot have a default or be optional");
    if (!detail::scalar_leaf_type(entry_field.m_type))
        throw Error("A constrained map entry must contain scalar values or arrays");

    return Field{name, Type::table(detail::make_open_table_schema(entry_field))};
}

namespace detail
{
/** @internal @brief Visits each schema once per definitions namespace. */
struct DefinitionGraph
{
    struct Node
    {
        const Schema* schema;
        const Schema* scope;
        std::string path;
        bool finite = false;
    };
    std::vector<Node> nodes;
    std::unordered_map<const Schema*, std::unordered_map<const Schema*, std::size_t>> indices;

    bool add(const Schema& schema, const Schema* scope, std::string_view path)
    {
        if (!indices[&schema].emplace(scope, nodes.size()).second)
            return false;
        nodes.push_back(Node{&schema, scope, std::string{path}});
        return true;
    }

    bool finite(const Schema& schema, const Schema* scope) const
    {
        scope = definition_scope(schema, scope);
        return nodes[indices.at(&schema).at(scope)].finite;
    }
};

/** @internal @brief Checks nested schema declarations before any values are normalized. */
inline void validate_type_definition(const Type& type, std::string_view path,
                                     DefinitionGraph& graph, const Schema& owner,
                                     const Schema* scope);

/** @internal @brief Checks field constraints, element declarations, and defaults for consistency.
 */
inline void validate_field_definition(const Field& field, std::string_view path, bool allow_unnamed,
                                      DefinitionGraph& graph, const Schema& owner,
                                      const Schema* scope)
{
    const std::string field_path =
        field.m_unnamed ? std::string{path} : child_parameter_path(path, field.m_name);

    // Element metadata has its own pointer chain, independent of the type graph.
    // Check it before recursively inspecting constraints or default values.
    std::unordered_set<const Field*> elements;
    for (auto element = &field; element->m_array_element_field;
         element = element->m_array_element_field.get())
        if (!elements.insert(element).second)
            throw Error("Schema field '" + field_path +
                        "' has an owning pointer cycle in its array element fields");

    const auto* leaf_type = scalar_leaf_type(field.m_type);
    if (field.m_unnamed)
    {
        if (!allow_unnamed)
            throw Error("Schema field '" + field_path + "' must have a name");
        if (!field.m_name.empty())
            throw Error("An unnamed schema field cannot also have a name");
        if (field.m_default_value.has_value() || field.m_optional)
            throw Error("An unnamed field cannot have a default or be optional");
        if (!leaf_type)
            throw Error("Unnamed fields are only valid for scalar map entries or array elements");
    }
    else if (field.m_name.empty())
    {
        throw Error("Schema field names cannot be empty");
    }

    check_optional_default(field_path, field.m_optional, field.m_default_value.has_value());

    const auto check_bound = [&](const std::optional<Scalar>& bound, std::string_view bound_name)
    {
        if (!bound.has_value())
            return;
        if (!leaf_type || !is_numeric_type(*leaf_type))
        {
            throw Error("Schema field '" + field_path + "' has a " + std::string{bound_name} +
                        " bound but is not numeric");
        }

        if (!accepts_scalar_kind(*leaf_type, raw_single_to_kind(*bound)))
        {
            throw Error("Schema field '" + field_path + "' has a " + std::string{bound_name} +
                        " bound with the wrong scalar type");
        }
        validate_scalar(raw_single_to_kind(*bound), *bound,
                        field_path + " (" + std::string{bound_name} + " bound)");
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

    // Conflicting outer-dimension lengths admit no value; reject the declaration itself.
    if (field.m_type.holds<ArrayType>())
        if (const auto exact = field.m_type.get<ArrayType>().exact_elements)
        {
            if (field.m_min_elements && static_cast<std::size_t>(*field.m_min_elements) > *exact)
                throw Error("Schema field '" + field_path +
                            "' has a minimum length greater "
                            "than its exact array length " +
                            std::to_string(*exact));
            if (field.m_max_elements && static_cast<std::size_t>(*field.m_max_elements) < *exact)
                throw Error("Schema field '" + field_path +
                            "' has a maximum length smaller "
                            "than its exact array length " +
                            std::to_string(*exact));
        }

    if (field.m_allowed_values.has_value())
    {
        if (!leaf_type)
            throw Error("Schema field '" + field_path + "' has allowed values but is not scalar");

        for (const auto& allowed : field.m_allowed_values.value())
        {
            if (!accepts_scalar_kind(*leaf_type, raw_single_to_kind(allowed)))
                throw Error("Schema field '" + field_path +
                            "' has an allowed value with the wrong scalar type");
            validate_scalar(raw_single_to_kind(allowed), allowed, field_path + " (allowed value)");
        }
    }

    validate_type_definition(field.m_type, field_path, graph, owner, scope);

    if (field.m_array_element_field)
    {
        if (!field.m_type.holds<ArrayType>())
            throw Error("Schema field '" + field_path +
                        "' has an array element field but is not an array");
        validate_field_definition(*field.m_array_element_field, field_path + " <array element>",
                                  true, graph, owner, scope);
    }

    if (field.m_default_value.has_value())
    {
        ValidationErrors errors{false};
        normalize_value<false>(*field.m_default_value, field.m_type, field_path + " (default)",
                               errors, &field);
    }
}

/** @internal @brief Selects a default's tagged payload if its discriminator is usable. */
inline const Schema* default_alternative(const TableValue& table, const TaggedTableType& tagged)
{
    const auto discriminator = table.find(tagged.discriminator);
    if (discriminator == table.end() || !discriminator->second.holds<Scalar>())
        return nullptr;
    const auto* tag = std::get_if<std::string>(&discriminator->second.get<Scalar>());
    if (!tag)
        return nullptr;
    const auto alternative = tagged.alternatives.find(*tag);
    return alternative == tagged.alternatives.end() ? nullptr : alternative->second.get();
}

/** @internal @brief Walks defaults without copying values, checking constraints, or callbacks. */
inline void validate_default_termination(const Value& value, const Type& type, const Schema& owner,
                                         std::string_view path, const DefaultExpansion* defaults,
                                         const Schema* scope);

inline void validate_table_default_termination(const TableValue& table, const Schema& schema,
                                               std::string_view path,
                                               const DefaultExpansion* defaults,
                                               const Schema* scope)
{
    scope = definition_scope(schema, scope);
    if (schema.tagged)
    {
        if (const auto* selected = default_alternative(table, *schema.tagged))
            validate_table_default_termination(table, *selected, path, defaults, scope);
        return;
    }

    for (const auto& field : schema.fields)
    {
        const auto entry = table.find(field.m_name);
        const auto field_path = child_parameter_path(path, field.m_name);
        if (entry != table.end())
            validate_default_termination(entry->second, field.m_type, schema, field_path, defaults,
                                         scope);
        else if (field.m_default_value)
        {
            if (defaults && defaults->contains(field, scope))
                throw Error(field_path + ": recursive default expansion cannot terminate.");
            const DefaultExpansion expansion{&field, defaults, scope};
            validate_default_termination(*field.m_default_value, field.m_type, schema, field_path,
                                         &expansion, scope);
        }
    }

    const Type* extra_type = schema.extra_entry_field  ? &schema.extra_entry_field->m_type
                             : schema.extra_entry_type ? &*schema.extra_entry_type
                                                       : nullptr;
    if (schema.allow_extra_entries && extra_type)
    {
        const auto known = schema.known_names();
        for (const auto& name : sorted_names(table))
            if (!known.contains(name))
                validate_default_termination(table.at(name), *extra_type, schema,
                                             child_parameter_path(path, name), defaults, scope);
    }
}

inline void validate_default_termination(const Value& value, const Type& type, const Schema& owner,
                                         std::string_view path, const DefaultExpansion* defaults,
                                         const Schema* scope)
{
    // Malformed values still receive the usual shape/type errors when validated.
    // This pass only detects default expansion that would never finish.
    if (type.holds<ArrayType>() && value.holds<ArrayValue>())
    {
        const auto& array = value.get<ArrayValue>();
        for (std::size_t i = 0; i < array.size(); ++i)
            validate_default_termination(array[i], *type.get<ArrayType>().element_type, owner,
                                         std::string{path} + "[" + std::to_string(i) + "]",
                                         defaults, scope);
    }
    else if (value.holds<TableValue>())
    {
        const auto& table = value.get<TableValue>();
        if (type.holds<RefType>())
            validate_table_default_termination(
                table, resolve_reference(type.get<RefType>(), &owner, scope, path), path, defaults,
                scope);
        else if (type.holds<TableType>())
            validate_table_default_termination(table, *type.get<TableType>().schema, path, defaults,
                                               scope);
        else if (type.holds<TaggedTableType>())
            if (const auto* selected = default_alternative(table, type.get<TaggedTableType>()))
                validate_table_default_termination(table, *selected, path, defaults, scope);
    }
}

/** @internal @brief Checks table keys, validators, recursion, and alternative or map declarations.
 */
inline void validate_schema_definition(const Schema& schema, std::string_view path,
                                       DefinitionGraph& graph, const Schema* scope)
{
    scope = definition_scope(schema, scope);
    if (!graph.add(schema, scope, path))
        return;
    for (const auto& name : sorted_names(schema.definitions))
    {
        const auto& definition = schema.definitions.at(name);
        if (name.empty() || !definition)
            throw Error("Schema definitions need nonempty names and non-null schemas");
        validate_schema_definition(*definition, child_parameter_path(path, "<" + name + ">"), graph,
                                   scope);
    }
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
            Type::tagged(schema.tagged->discriminator, schema.tagged->alternatives), path, graph,
            schema, scope);
        return;
    }

    for (const auto& field : schema.fields)
    {
        if (!names.insert(field.m_name).second)
        {
            throw Error("Schema has duplicate field '" + child_parameter_path(path, field.m_name) +
                        "'");
        }

        validate_field_definition(field, path, false, graph, schema, scope);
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
                                  child_parameter_path(path, "<map entry>"), true, graph, schema,
                                  scope);
    }
    else if (schema.extra_entry_type.has_value())
    {
        validate_type_definition(schema.extra_entry_type.value(),
                                 child_parameter_path(path, "<map entry>"), graph, schema, scope);
    }
}

inline void validate_type_definition(const Type& type, std::string_view path,
                                     DefinitionGraph& graph, const Schema& owner,
                                     const Schema* scope)
{
    type.visit(
        [&](const auto& value)
        {
            using T = std::decay_t<decltype(value)>;

            if constexpr (std::is_same_v<T, ArrayType>)
            {
                // Extra-entry types do not pass through field validation first.
                (void)scalar_leaf_type(type);
                validate_type_definition(*value.element_type, path, graph, owner, scope);
            }
            else if constexpr (std::is_same_v<T, TableType>)
            {
                if (!value.schema)
                    throw Error("A table schema cannot be null at '" + std::string{path} + "'");
                validate_schema_definition(*value.schema, path, graph, scope);
            }
            else if constexpr (std::is_same_v<T, RefType>)
            {
                validate_schema_definition(resolve_reference(value, &owner, scope, path), path,
                                           graph, scope);
            }
            else if constexpr (std::is_same_v<T, TaggedTableType>)
            {
                // Raw or subsequently mutated descriptors must obey the factory's invariants too.
                if (value.discriminator.empty() || value.alternatives.empty())
                    throw Error("A tagged table needs a nonempty discriminator and alternatives");
                for (const auto& tag : sorted_names(value.alternatives))
                {
                    if (tag.empty())
                        throw Error("A tagged table alternative cannot have an empty tag");
                    if (!value.alternatives.at(tag))
                        throw Error("Tagged alternative '" + tag + "' needs a non-null schema");
                    const auto& alternative = *value.alternatives.at(tag);
                    // A case consumes this table's payload. Dispatching the same table
                    // again can loop without descending into a child value. Recursion
                    // belongs in payload fields using Schema::self or Schema::ref().
                    if (alternative.tagged)
                        throw Error("Tagged alternative '" + tag +
                                    "' must be a field-based "
                                    "schema; recursive tagged dispatch is not supported");
                    // Low-level tagged descriptors do not inject this field. Require each
                    // payload's discriminator contract to agree with the dispatch tag.
                    const auto selector = std::find_if(
                        alternative.fields.begin(), alternative.fields.end(),
                        [&](const Field& entry) { return entry.m_name == value.discriminator; });
                    if (selector == alternative.fields.end() || selector->m_optional ||
                        !selector->m_type.template holds<SingleType>() ||
                        !std::holds_alternative<StringKind>(
                            selector->m_type.template get<SingleType>().kind) ||
                        !selector->m_allowed_values || selector->m_allowed_values->size() != 1 ||
                        selector->m_allowed_values->front() != Scalar{tag})
                        throw Error("Tagged alternative '" + tag +
                                    "' must declare required string discriminator '" +
                                    value.discriminator +
                                    "' with allowed_values containing only "
                                    "its tag; prefer Schema::Tagged() to prepare alternatives");
                    validate_schema_definition(alternative, child_parameter_path(path, tag), graph,
                                               scope);
                }
            }
        });
}

/** @internal @brief Whether a required value can terminate using currently finite schemas. */
inline bool finite_type(const Type& type, const Field* field, const Schema& owner,
                        const Schema* scope, const DefinitionGraph& graph)
{
    if (type.holds<ArrayType>())
    {
        const auto& array = type.get<ArrayType>();
        if (array.exact_elements.value_or(0) == 0 &&
            (!field || field->m_min_elements.value_or(0) == 0))
            return true;
        return finite_type(*array.element_type,
                           field ? field->m_array_element_field.get() : nullptr, owner, scope,
                           graph);
    }
    if (type.holds<RefType>())
        return graph.finite(resolve_reference(type.get<RefType>(), &owner, scope, ""), scope);
    if (type.holds<TableType>())
        return graph.finite(*type.get<TableType>().schema, scope);
    if (type.holds<TaggedTableType>())
    {
        for (const auto& [tag, alternative] : type.get<TaggedTableType>().alternatives)
            if (graph.finite(*alternative, scope))
                return true;
        return false;
    }
    return true;
}

inline void validate_termination(DefinitionGraph& graph)
{
    // Least fixed point: leaf schemas become finite first, then their dependents.
    // A tagged choice needs one finite alternative; a table needs all required fields.
    bool changed;
    do
    {
        changed = false;
        for (auto& node : graph.nodes)
        {
            if (node.finite)
                continue;
            const auto& schema = *node.schema;
            bool finite = true;
            if (schema.tagged)
            {
                finite = false;
                for (const auto& [tag, alternative] : schema.tagged->alternatives)
                    finite |= graph.finite(*alternative, node.scope);
            }
            else
                for (const auto& field : schema.fields)
                    if ((!field.m_optional || field.m_default_value) &&
                        !finite_type(field.m_type, &field, schema, node.scope, graph))
                    {
                        finite = false;
                        break;
                    }
            if (finite)
                changed = node.finite = true;
        }
    } while (changed);

    // Report the innermost offending declaration before a containing schema.
    for (auto entry = graph.nodes.rbegin(); entry != graph.nodes.rend(); ++entry)
    {
        const auto& node = *entry;
        if (!node.finite)
        {
            auto path = node.path;
            for (const auto& field : node.schema->fields)
                if ((!field.m_optional || field.m_default_value) &&
                    !finite_type(field.m_type, &field, *node.schema, node.scope, graph))
                {
                    path = child_parameter_path(path, field.m_name);
                    break;
                }
            throw Error("Schema field '" + path +
                        "' requires infinite recursion through schema references; no finite value "
                        "is possible.");
        }
    }

    for (const auto& node : graph.nodes)
        for (const auto& field : node.schema->fields)
            if (field.m_default_value)
            {
                const DefaultExpansion expansion{&field, nullptr, node.scope};
                validate_default_termination(
                    *field.m_default_value, field.m_type, *node.schema,
                    child_parameter_path(node.path, field.m_name) + " (default)", &expansion,
                    node.scope);
            }
}

}  // namespace detail

inline void Schema::validate() const
{
    detail::DefinitionGraph graph;
    detail::validate_schema_definition(*this, "", graph, nullptr);
    detail::validate_termination(graph);
}

}  // namespace tiny_schema
