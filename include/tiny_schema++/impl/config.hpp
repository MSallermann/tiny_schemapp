// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Owning, schema-validated configurations with typed and borrowed value access.
 */
#include "normalization.hpp"
#include "value_converters.hpp"

namespace tiny_schema
{
struct Config
{
    // Construct this at the boundary between parsing and domain-object construction. After the
    // constructor succeeds, every declared key exists, defaults have been inserted, nested tables
    // are normalized, and field constraints have been checked.
    Config(const TableValue& raw_values, const Schema& schema, const std::string& outer_name = "")
        : values_(detail::normalize_config_values(raw_values, schema, outer_name))
    {
    }

    bool contains(std::string_view name) const
    {
        return values_.contains(std::string{name});
    }

    /**
     * @brief Borrows a named validated value; missing names throw Error.
     *
     * The Config must outlive the view and its derived views/iterators. Indexing a
     * temporary Config is disabled to prevent immediately dangling views.
     */
    ValueView operator[](std::string_view name) const&
    {
        return ValueView(at(name), std::string{name});
    }
    ValueView operator[](std::string_view) const&& = delete;

    /**
     * @brief Reads a named value into T using its default or a local converter.
     *
     * T selects the representation; get<std::vector<double>>("vec"), for example,
     * uses the built-in array conversion and converts each element to double.
     * Constraints and defaults come from this Config's explicit schema, not T.
     * A local converter can match all of T or compose through supported containers.
     * @throws Error For a missing name or conversion failure, with nested cause.
     * @see ValueConverterFor, make_converter, ValueView::as
     */
    template <typename T, typename Converter = converter<T>>
    T get(std::string_view name, const Converter& conversion = {}) const
    {
        return ValueView(at(name), std::string{name}).template as<T>(conversion);
    }

    const Value& at(std::string_view name) const
    {
        const auto it = values_.find(std::string{name});
        if (it == values_.end())
        {
            throw Error("Missing validated parameter '" + std::string{name} + "'");
        }
        return it->second;
    }

    // Replace matching top-level values, then normalize and validate the complete result.
    Config with_values(const TableValue& additions, const Schema& destination_schema) const
    {
        auto merged = values_;
        for (const auto& [name, value] : additions) merged.insert_or_assign(name, value);
        return Config(merged, destination_schema);
    }

    Config with_values(std::initializer_list<TableEntry> additions,
                       const Schema& destination_schema) const
    {
        return with_values(make_table(additions), destination_schema);
    }

    /// @brief Borrows the stored table from a live configuration.
    const TableValue& values() const&
    {
        return values_;
    }

    /// @brief Transfers the stored table when consuming an owning configuration.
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
    template <typename Base>
        requires std::has_virtual_destructor_v<Base>
    friend class TaggedBinding;

    friend TableValue detail::run_schema_validators(TableValue values, const Schema& schema,
                                                    std::string_view path);
};

/** @internal @brief Runs table callbacks once after field normalization, preserving nested causes.
 */
inline TableValue detail::run_schema_validators(TableValue values, const Schema& schema,
                                                std::string_view path)
{
    if (schema.validators.empty())
        return values;

    // Field validation and normalization are complete. Do not reapply the schema.
    Config config(std::move(values));
    for (const auto& validator : schema.validators)
    {
        try
        {
            validator(config);
        }
        catch (...)
        {
            std::throw_with_nested(
                Error("Error while validating table '" +
                      (path.empty() ? std::string{"<root>"} : std::string{path}) + "'"));
        }
    }

    return std::move(config.values_);
}

}  // namespace tiny_schema
