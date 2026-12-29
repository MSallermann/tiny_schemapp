// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

#include "config.hpp"

namespace tiny_schema::detail
{
enum class BindingShape
{
    leaf,
    vector,
    array,
    map,
    tensor
};

template <typename T>
struct BindingContainer
{
    static constexpr auto shape = BindingShape::leaf;
};

template <typename T, typename Allocator>
struct BindingContainer<std::vector<T, Allocator>>
{
    static constexpr auto shape = BindingShape::vector;
    using element = T;
};

template <typename T, std::size_t N>
struct BindingContainer<std::array<T, N>>
{
    static constexpr auto shape = BindingShape::array;
    static constexpr auto size = N;
    using element = T;
};

template <typename T, typename Compare, typename Allocator>
struct BindingContainer<std::map<std::string, T, Compare, Allocator>>
{
    static constexpr auto shape = BindingShape::map;
    using element = T;
};

template <typename T, typename Hash, typename Equal, typename Allocator>
struct BindingContainer<std::unordered_map<std::string, T, Hash, Equal, Allocator>>
{
    static constexpr auto shape = BindingShape::map;
    using element = T;
};

template <typename T, std::size_t Rank>
struct BindingContainer<Tensor<T, Rank>>
{
    static constexpr auto shape = BindingShape::tensor;
    static constexpr auto rank = Rank;
    using element = T;
};

inline Config binding_table(const Value& value, std::string_view path)
{
    if (!value.holds<TableValue>())
        throw Error("Expected binding field '" + std::string{path} + "' to be a table");
    // The parent binding has already validated and normalized this subtree. Preserve its
    // fields without implicitly applying a domain type's static schema a second time.
    Schema open;
    open.allow_extra_entries = true;
    return Config(value.get<TableValue>(), open, std::string{path});
}

struct NativeBindingValues
{
    template <typename T>
    static constexpr bool readable =
        std::is_arithmetic_v<T> || std::same_as<T, std::string> || ConstructibleFromConfig<T> ||
        std::same_as<T, Config> || std::same_as<T, Value> || std::same_as<T, Scalar>;

    template <typename T>
    T read(const Value& value, std::string_view path) const
    {
        if constexpr (std::same_as<T, Config>)
            return binding_table(value, path);
        else if constexpr (ConstructibleFromConfig<T>)
            return T::from_config(binding_table(value, path));
        else if constexpr (std::same_as<T, Value>)
            return value;
        else if constexpr (std::same_as<T, Scalar>)
        {
            if (!value.holds<Scalar>())
                throw Error("Expected binding field '" + std::string{path} + "' to be scalar");
            return value.get<Scalar>();
        }
        else
            return tiny_schema::get_single<T>(value, path);
    }
};

template <typename Binding>
struct ChildBindingValues
{
    Binding binding;

    template <typename T>
    static constexpr bool readable = std::same_as<T, typename Binding::value_type>;

    template <typename T>
    T read(const Value& value, std::string_view path) const
    {
        return binding.from_config(binding_table(value, path));
    }
};

template <typename T, typename Leaf = NativeBindingValues>
inline constexpr bool binding_readable = []
{
    using Container = BindingContainer<T>;
    if constexpr (Container::shape == BindingShape::leaf)
        return Leaf::template readable<T>;
    else if constexpr (Container::shape == BindingShape::tensor)
        return std::same_as<Leaf, NativeBindingValues> &&
               (std::is_arithmetic_v<typename Container::element> ||
                std::same_as<typename Container::element, std::string>);
    else
        return binding_readable<typename Container::element, Leaf>;
}();

template <typename T, typename Leaf = NativeBindingValues>
T read_binding_value(const Value& value, std::string_view path, const Leaf& leaf = {})
{
    static_assert(binding_readable<T, Leaf>, "Unsupported binding value conversion");
    using Container = BindingContainer<T>;
    if constexpr (Container::shape == BindingShape::vector ||
                  Container::shape == BindingShape::array)
    {
        if (!value.holds<ArrayValue>())
            throw Error("Expected binding field '" + std::string{path} + "' to be an array");
        const auto& array = value.get<ArrayValue>();
        auto read = [&](std::size_t index)
        {
            return read_binding_value<typename Container::element>(
                array[index], std::string{path} + "[" + std::to_string(index) + "]", leaf);
        };
        if constexpr (Container::shape == BindingShape::vector)
        {
            T result;
            result.reserve(array.size());
            for (std::size_t i = 0; i < array.size(); ++i) result.push_back(read(i));
            return result;
        }
        else
        {
            if (array.size() != Container::size)
                throw Error("Binding field '" + std::string{path} + "' has the wrong array length");
            return [&]<std::size_t... I>(std::index_sequence<I...>)
            { return T{read(I)...}; }(std::make_index_sequence<Container::size>{});
        }
    }
    else if constexpr (Container::shape == BindingShape::map)
    {
        if (!value.holds<TableValue>())
            throw Error("Expected binding field '" + std::string{path} + "' to be a table");
        T result;
        for (const auto& [key, element] : value.get<TableValue>())
            result.emplace(key, read_binding_value<typename Container::element>(
                                    element, child_parameter_path(path, key), leaf));
        return result;
    }
    else if constexpr (Container::shape == BindingShape::tensor)
        return tiny_schema::get_tensor<typename Container::element, Container::rank>(value, path);
    else
        return leaf.template read<T>(value, path);
}

// Native values use to_value directly. Only explicit child bindings need a recursive writer
// to convert domain objects without requiring methods on those objects.
template <typename T, typename Binding>
Value write_bound_value(const T& value, const Binding& binding)
{
    using Container = BindingContainer<T>;
    if constexpr (Container::shape == BindingShape::vector ||
                  Container::shape == BindingShape::array)
    {
        ArrayValue result;
        result.reserve(value.size());
        for (const auto& element : value) result.push_back(write_bound_value(element, binding));
        return Value{std::move(result)};
    }
    else if constexpr (Container::shape == BindingShape::map)
    {
        TableValue result;
        for (const auto& [key, element] : value)
            result.emplace(key, write_bound_value(element, binding));
        return Value{std::move(result)};
    }
    else
        return to_value(binding.to_config(value));
}
}  // namespace tiny_schema::detail
