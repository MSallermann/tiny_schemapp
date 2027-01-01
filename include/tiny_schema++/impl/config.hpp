// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Owning, schema-validated configurations with typed and borrowed value access.
 */
#include "normalization.hpp"
#include "value_converters.hpp"
#include "value_builders.hpp"

namespace tiny_schema
{
/**
 * @brief An owning table of configuration values, with typed and borrowed access.
 *
 * The public constructor applies an explicit schema. Defaults become stored values;
 * optional fields may remain absent. The schema itself is not
 * retained. Copies own independent value trees. Reading a child with get<Config>()
 * copies its stored values without applying another schema.
 */
struct Config
{
    /**
     * @brief Normalizes an input table and checks it against a schema.
     * @param raw_values Input entries; copied as needed and never modified.
     * @param schema Field declarations, defaults, extra-entry policy, and validators.
     * @param outer_name Optional diagnostic prefix, such as a filename or parent key.
     *
     * Checks the schema definition, fills defaults, validates nested tables, then
     * runs cross-field validators on normalized values. Missing required entries
     * and undeclared keys in a closed schema are rejected.
     * Independent input failures are collected in declaration/index order, with
     * map and extra keys sorted. Invalid branches skip dependent checks; validators
     * run only on tables whose fields and children passed validation. Every validator
     * on such a table runs even if an earlier callback rejects it.
     * @throws Error With the complete validation report in what(), including validator
     *               cause messages. Invalid schema declarations fail immediately.
     *               No partially validated Config is returned.
     * @code
     * Config config(make_table({{"steps", 10}}),
     *               Schema{Field::Int("steps").min(0)}, "simulation");
     * @endcode
     */
    Config(const TableValue& raw_values, const Schema& schema, const std::string& outer_name = "")
        : values_(detail::normalize_config_values(raw_values, schema, outer_name))
    {
    }

    /**
     * @brief Checks whether a top-level entry is present, including applied defaults.
     * @param name Literal key; dots are part of the name, not a nested lookup path.
     * @return True if the entry is stored. Does not insert or convert a value.
     * get<std::optional<T>>() also returns std::nullopt when the entry is absent.
     */
    bool contains(std::string_view name) const
    {
        return values_.contains(std::string{name});
    }

    /**
     * @brief Borrows a named validated value; missing names throw Error.
     * @param name Literal top-level key, used as the view's diagnostic path.
     * @return A ValueView for conversion with as<T>() or inspection with
     *         as_array()/as_table(); no value tree is copied.
     *
     * The Config must outlive the view and its derived views/iterators. Indexing a
     * temporary Config is disabled to prevent immediately dangling views.
     * @throws Error If name is absent.
     * @code
     * for (auto sample : config["samples"].as_array())
     *     process(sample.as<double>());
     * @endcode
     */
    ValueView operator[](std::string_view name) const&
    {
        return ValueView(at(name), detail::child_parameter_path("", name));
    }
    ValueView operator[](std::string_view) const&& = delete;

    /**
     * @brief Reads a named value into T using its default or a local converter.
     * @tparam T Destination type, such as int, std::string, or an application type.
     * @tparam Converter Conversion policy; normally inferred from conversion.
     * @param name Literal top-level key; use a child Config or TableView to descend.
     * @param conversion Borrowed for this call; defaults to converter<T>{}.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return The converted T. Provided converters return owning values; a custom
     *         converter must document any references it retains to the input.
     *
     * T selects the representation; get<std::vector<double>>("vec"), for example,
     * uses the built-in array conversion and converts each element to double.
     * Constraints and defaults come from this Config's explicit schema, not T.
     * A local converter can match all of T or compose through supported containers.
     * @throws Error For a missing required name or conversion failure, with nested cause.
     * For std::optional<T>, an absent name returns std::nullopt; an explicit Null value
     * also converts to std::nullopt.
     * @see ValueConverterFor, make_converter, ValueView::as
     * @code
     * auto samples = config.get<std::vector<double>>("samples");
     * auto atom = config.get<Atom>("atom", atom_binding);
     * @endcode
     */
    template <typename T, typename Converter = converter<T>>
        requires(!std::same_as<Converter, ReadContext>)
    T get(std::string_view name, const Converter& conversion = {},
          const ReadContext& context = {}) const
    {
        if constexpr (detail::OptionalTraits<std::remove_cvref_t<T>>::value)
            if (!contains(name))
                return std::nullopt;
        return ValueView(at(name), detail::child_parameter_path("", name))
            .template as<T>(conversion, context);
    }

    /** @brief Reads a named value with its default converter and per-call context. */
    template <typename T>
    T get(std::string_view name, const ReadContext& context) const
    {
        return get<T>(name, converter<T>{}, context);
    }

    /**
     * @brief Borrows raw storage for a top-level entry without converting it.
     * @param name Literal key to look up.
     * @return A reference valid while this Config's storage remains alive and unchanged.
     * @throws Error If name is absent.
     * Use operator[] for checked views and diagnostic paths, or get<T>() for
     * an owning application value. Do not retain this reference from a temporary.
     */
    const Value& at(std::string_view name) const
    {
        const auto it = values_.find(std::string{name});
        if (it == values_.end())
        {
            throw detail::ValueError(detail::child_parameter_path("", name) +
                                     ": missing configuration entry.");
        }
        return it->second;
    }

    /**
     * @brief Creates a validated copy with top-level entries added or replaced.
     * @param additions Entries to insert or replace; nested tables are replaced whole,
     *                  not merged recursively. Both inputs remain unchanged.
     * @param destination_schema Schema for the complete merged table, including
     *                           values and defaults already stored in this Config.
     * @return An independent Config normalized under destination_schema.
     * @throws Error If the merged table or destination schema is invalid.
     * Even empty additions trigger validation. This operation does not remove keys.
     */
    Config with_values(const TableValue& additions, const Schema& destination_schema) const
    {
        auto merged = values_;
        for (const auto& [name, value] : additions) merged.insert_or_assign(name, value);
        return Config(merged, destination_schema);
    }

    /**
     * @brief Builds replacements from named C++ values and validates the merged copy.
     * @param additions Key/value pairs converted through to_value(); for duplicate
     *                  keys in this list, the first entry wins, as in make_table().
     * @param destination_schema Schema applied to the complete merged result.
     * @return An independent Config; the source is unchanged.
     * @throws Error On schema or value validation failure. Converter exceptions propagate.
     * @code
     * auto updated = config.with_values({{"steps", 20}}, settings_binding.schema());
     * @endcode
     * @see with_values(const TableValue&, const Schema&) const
     */
    Config with_values(std::initializer_list<TableEntry> additions,
                       const Schema& destination_schema) const
    {
        return with_values(make_table(additions), destination_schema);
    }

    /**
     * @brief Borrows the complete stored table without copying its values.
     * @return A const reference valid while this Config's storage remains unchanged.
     * Used for parser or serializer interoperability. Prefer get<T>() for typed
     * access. Retaining a reference obtained from a temporary is unsafe.
     */
    const TableValue& values() const&
    {
        return values_;
    }

    /**
     * @brief Transfers the owned table out of an rvalue configuration.
     * @return The table, moved without deep-copying its values.
     * Call as std::move(config).values() when the Config is no longer needed.
     * The source remains valid but its contents are unspecified; discard its
     * borrowed views before consuming it. No schema validation is performed.
     */
    TableValue values() &&
    {
        return std::move(values_);
    }

   private:
    TableValue values_;

    // Copies already-normalized child tables without rerunning their validators.
    Config(TableValue values) : values_(std::move(values)) {}

    friend struct converter<Config>;
    // Tagged bindings strip the discriminator from a payload they have already validated.
    template <typename ValueType, typename Storage>
    friend class TaggedBinding;

    friend TableValue detail::run_schema_validators(TableValue values, const Schema& schema,
                                                    std::string_view path,
                                                    detail::ValidationErrors& errors);
};

// Runs every callback on a valid table, collecting each complete cause chain.
inline TableValue detail::run_schema_validators(TableValue values, const Schema& schema,
                                                std::string_view path, ValidationErrors& errors)
{
    if (schema.validators.empty())
        return values;

    // Field validation and normalization are complete. Do not reapply the schema.
    Config config(std::move(values));
    for (const auto& validator : schema.validators)
    {
        errors.check(
            [&]
            {
                try
                {
                    validator(config);
                }
                catch (...)
                {
                    std::throw_with_nested(
                        ValueError("Error while validating table '" + value_location(path) + "'"));
                }
            });
    }

    return std::move(config.values_);
}

}  // namespace tiny_schema
