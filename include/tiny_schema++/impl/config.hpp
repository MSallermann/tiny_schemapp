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

    template <typename T>
    auto get_single(std::string_view name) const
    {
        // Domain types may opt in by defining:
        //   static T from_config(const Config&);
        // Primitive types are read directly from Scalar.
        const auto& value = at(name);

        if constexpr (ConstructibleFromConfig<T>)
        {
            if (!value.holds<TableValue>())
            {
                throw Error("Error when trying to access `" + std::string{name} +
                            ". It is not a primitive type and therefore has to be "
                            "constructed from a table.");
            }

            auto p = Config(value.get<TableValue>());

            try
            {
                return T::from_config(p);
            }
            catch (...)
            {
                std::throw_with_nested(
                    Error("Error when applying `from_config` to '" + std::string{name} + "'"));
            }
        }
        else
        {
            return tiny_schema::get_single<T>(value, name);
        }
    }

    template <typename T>
    std::vector<T> get_array(std::string_view name) const
    {
        // Arrays of domain types additionally require static schema(); each table element is
        // validated against that schema before from_config is called.
        const auto& value = at(name);

        if (!value.holds<ArrayValue>())
        {
            throw Error("Expected parameter '" + std::string{name} + "' to be an array");
        }

        if constexpr (ConstructibleFromConfig<T>)
        {
            const auto& arr = value.get<ArrayValue>();

            std::vector<T> out;
            out.reserve(arr.size());

            for (std::size_t i = 0; i < arr.size(); ++i)
            {
                const auto& elem = arr[i];

                if (!elem.holds<TableValue>())
                {
                    throw Error("Expected element '" + std::string{name} + "[" + std::to_string(i) +
                                "]' to be a table");
                }

                try
                {
                    out.push_back(T::from_config(Config{elem.get<TableValue>(), T::schema()}));
                }
                catch (...)
                {
                    std::throw_with_nested(Error("Error when applying `from_config` to '" +
                                                 std::string{name} + "[" + std::to_string(i) +
                                                 "]'"));
                }
            }

            return out;
        }
        else
        {
            return tiny_schema::get_array<T>(value, name);
        }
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

    template <typename T>
    std::unordered_map<std::string, T> get_map(std::string_view name) const
    {
        // Maps use table keys as map keys. T may be a primitive or a domain type implementing the
        // same schema()/from_config protocol used by get_array<T>().
        const auto& value = at(name);

        if (!value.holds<TableValue>())
        {
            throw Error("Expected parameter '" + std::string{name} + "' to be a table");
        }

        const auto& tbl = value.get<TableValue>();

        std::unordered_map<std::string, T> out;
        out.reserve(tbl.size());

        for (const auto& [key, elem] : tbl)
        {
            if constexpr (ConstructibleFromConfig<T>)
            {
                if (!elem.template holds<TableValue>())
                {
                    throw Error("Expected entry '" + std::string{name} + "." + key +
                                "' to be a table");
                }

                try
                {
                    out.emplace(
                        key, T::from_config(Config{elem.template get<TableValue>(), T::schema()}));
                }
                catch (...)
                {
                    std::throw_with_nested(Error("Error when applying `from_config` to '" +
                                                 std::string{name} + "." + key + "'"));
                }
            }
            else
            {
                out.emplace(key, tiny_schema::get_single<T>(elem, std::string{name} + "." + key));
            }
        }

        return out;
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
