// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

// Validated configuration access and domain-object conversion.
#include "normalization.hpp"

namespace tiny_schema
{
template <typename T>
concept HasSchema = requires(Schema schema) {
    { T::schema() } -> std::same_as<Schema>;
};

template <typename T>
concept ConstructibleFromConfig = requires(const Config& config) {
    { T::from_config(config) } -> std::same_as<T>;
};

namespace detail
{
template <typename Factory>
concept ConfigFactory = std::invocable<Factory&, const Config&> &&
                        (!std::is_void_v<std::invoke_result_t<Factory&, const Config&>>);
}  // namespace detail

struct Config
{
    // Construct this at the boundary between parsing and domain-object construction. After the
    // constructor succeeds, every declared key exists, defaults have been inserted, nested tables
    // are normalized, and field constraints have been checked.
    Config(const TableValue& raw_values, const Schema& schema, const std::string& outer_name = "")
        : values_(normalize_config_values(raw_values, schema, outer_name))
    {
    }

    bool contains(std::string_view name) const
    {
        return values_.contains(std::string{name});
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

    Config get_table(std::string_view name) const
    {
        const auto& value = at(name);

        if (!value.holds<TableValue>())
        {
            throw Error("Error when trying to access `" + std::string{name} +
                        "` with `get_table`. It is not a table.");
        }

        return Config(value.get<TableValue>());
    }

    template <detail::ConfigFactory Factory>
    auto get_table(std::string_view name, Factory&& factory) const
    {
        return get_single(name, std::forward<Factory>(factory));
    }

    template <detail::ConfigFactory Factory>
    auto get_table(std::string_view name, const Schema& schema, Factory&& factory) const
    {
        return get_single(name, schema, std::forward<Factory>(factory));
    }

    template <typename T>
    auto get_single(std::string_view name) const
    {
        if constexpr (ConstructibleFromConfig<T>)
            return get_single(name, [](const Config& child) { return T::from_config(child); });
        else
            return tiny_schema::get_single<T>(at(name), name);
    }

    template <ConstructibleFromConfig T>
    T get_single(std::string_view name, const Schema& schema) const
    {
        return get_single(name, schema, [](const Config& child) { return T::from_config(child); });
    }

    template <detail::ConfigFactory Factory>
    auto get_single(std::string_view name, Factory&& factory) const
    {
        return construct_with_factory(at(name), name, factory, nullptr);
    }

    template <detail::ConfigFactory Factory>
    auto get_single(std::string_view name, const Schema& schema, Factory&& factory) const
    {
        return construct_with_factory(at(name), name, factory, &schema);
    }

    template <typename T>
    std::vector<T> get_array(std::string_view name) const
    {
        if constexpr (ConstructibleFromConfig<T>)
            return get_array(name, [](const Config& child) { return T::from_config(child); });
        else
            return tiny_schema::get_array<T>(at(name), name);
    }

    template <ConstructibleFromConfig T>
    std::vector<T> get_array(std::string_view name, const Schema& schema) const
    {
        return get_array(name, schema, [](const Config& child) { return T::from_config(child); });
    }

    template <detail::ConfigFactory Factory>
    auto get_array(std::string_view name, Factory&& factory) const
    {
        return array_with_factory(name, factory, nullptr);
    }

    template <detail::ConfigFactory Factory>
    auto get_array(std::string_view name, const Schema& schema, Factory&& factory) const
    {
        return array_with_factory(name, factory, &schema);
    }

    template <typename T>
    std::unordered_map<std::string, T> get_map(std::string_view name) const
    {
        if constexpr (ConstructibleFromConfig<T>)
        {
            return get_map(name, [](const Config& child) { return T::from_config(child); });
        }
        else
        {
            const auto& value = at(name);
            if (!value.holds<TableValue>())
                throw Error("Expected parameter '" + std::string{name} + "' to be a table");
            const auto& table = value.get<TableValue>();
            std::unordered_map<std::string, T> result;
            result.reserve(table.size());
            for (const auto& [key, element] : table)
                result.emplace(key,
                               tiny_schema::get_single<T>(element, std::string{name} + "." + key));
            return result;
        }
    }

    template <ConstructibleFromConfig T>
    std::unordered_map<std::string, T> get_map(std::string_view name, const Schema& schema) const
    {
        return get_map(name, schema, [](const Config& child) { return T::from_config(child); });
    }

    template <detail::ConfigFactory Factory>
    auto get_map(std::string_view name, Factory&& factory) const
    {
        return map_with_factory(name, factory, nullptr);
    }

    template <detail::ConfigFactory Factory>
    auto get_map(std::string_view name, const Schema& schema, Factory&& factory) const
    {
        return map_with_factory(name, factory, &schema);
    }

    template <typename T>
    std::vector<T> get_flat_array(std::string_view name) const
    {
        return tiny_schema::get_flat_array<T>(at(name), name);
    }

    template <typename T, std::size_t Rank>
    Tensor<T, Rank> get_tensor(std::string_view name) const
    {
        return tiny_schema::get_tensor<T, Rank>(at(name), name);
    }

    template <typename T, std::size_t Rank, typename Factory>
        requires std::invocable<Factory&, const Tensor<T, Rank>&> &&
                 (!std::is_void_v<std::invoke_result_t<Factory&, const Tensor<T, Rank>&>>)
    auto get_tensor(std::string_view name, Factory&& factory) const
    {
        const auto tensor = get_tensor<T, Rank>(name);
        try
        {
            return std::invoke(factory, tensor);
        }
        catch (...)
        {
            std::throw_with_nested(
                Error("Error when applying tensor factory to '" + std::string{name} + "'"));
        }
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

    const TableValue& values() const
    {
        return values_;
    }

   private:
    TableValue values_;

    // private constructor, that circumvents validation
    Config(TableValue values) : values_(std::move(values)) {}

    template <typename Factory>
    auto array_with_factory(std::string_view name, Factory& factory, const Schema* schema) const
    {
        const auto& value = at(name);
        if (!value.holds<ArrayValue>())
            throw Error("Expected parameter '" + std::string{name} + "' to be an array");
        using Result = std::remove_cvref_t<std::invoke_result_t<Factory&, const Config&>>;
        const auto& array = value.get<ArrayValue>();
        std::vector<Result> result;
        result.reserve(array.size());
        for (std::size_t i = 0; i < array.size(); ++i)
            result.push_back(construct_with_factory(
                array[i], std::string{name} + "[" + std::to_string(i) + "]", factory, schema));
        return result;
    }

    template <typename Factory>
    auto map_with_factory(std::string_view name, Factory& factory, const Schema* schema) const
    {
        const auto& value = at(name);
        if (!value.holds<TableValue>())
            throw Error("Expected parameter '" + std::string{name} + "' to be a table");
        using Result = std::remove_cvref_t<std::invoke_result_t<Factory&, const Config&>>;
        const auto& table = value.get<TableValue>();
        std::unordered_map<std::string, Result> result;
        result.reserve(table.size());
        for (const auto& [key, element] : table)
            result.emplace(key, construct_with_factory(element, std::string{name} + "." + key,
                                                       factory, schema));
        return result;
    }

    template <typename Factory>
    static auto construct_with_factory(const Value& value, std::string_view path, Factory& factory,
                                       const Schema* schema)
    {
        if (!value.holds<TableValue>())
            throw Error("Expected parameter '" + std::string{path} + "' to be a table");
        try
        {
            // Construct directly from the stored table; only explicit schemas trigger validation.
            const Config child = schema
                                     ? Config(value.get<TableValue>(), *schema, std::string{path})
                                     : Config(value.get<TableValue>());
            return std::invoke(factory, child);
        }
        catch (...)
        {
            std::throw_with_nested(
                Error("Error when applying factory to '" + std::string{path} + "'"));
        }
    }

    friend TableValue run_schema_validators(TableValue values, const Schema& schema,
                                            std::string_view path);
};

inline TableValue run_schema_validators(TableValue values, const Schema& schema,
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

inline Value to_value(const Config& value)
{
    return to_value(value.values());
}

}  // namespace tiny_schema
