// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/**
 * @file
 * @brief Storage adapters for tagged bindings, independent of serialized schemas.
 */
#include <any>
#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>

namespace tiny_schema
{
/**
 * @brief Default storage adapter for tagged<ValueType>().
 * @tparam ValueType The complete value returned by the tagged binding.
 *
 * Specialize this template, or pass a local adapter to tagged<ValueType>(key, storage).
 * For each registered concrete T the adapter supplies two const operations:
 * wrap<T>(T) -> ValueType and get_if<T>(const ValueType&) -> const T*.
 * wrap owns the constructed payload; get_if returns null for a different payload,
 * otherwise a pointer valid while the input value remains alive and unchanged.
 * Access must not mutate the value or adapter. The binding owns a copy of the adapter.
 * Captured dependencies must outlive its use.
 *
 * Supplied adapters support std::any, std::variant, and std::unique_ptr<Base>.
 * The primary template has no operations. An adapter defines storage and access,
 * not schemas or serialization; the registered record bindings supply those.
 */
template <typename ValueType>
struct tagged_storage
{
};

/** @brief Stores copyable concrete payloads in std::any with exact type matching. */
template <>
struct tagged_storage<std::any>
{
    template <typename T>
        requires std::is_copy_constructible_v<T> && std::is_constructible_v<T, T&&>
    std::any wrap(T value) const
    {
        return std::any(std::in_place_type<T>, std::move(value));
    }

    template <typename T>
    const T* get_if(const std::any& value) const noexcept
    {
        return std::any_cast<T>(&value);
    }
};

/** @brief Stores payloads in their exact, unique std::variant alternative. */
template <typename... Alternatives>
struct tagged_storage<std::variant<Alternatives...>>
{
    template <typename T>
        requires((std::size_t{0} + ... + std::size_t(std::same_as<T, Alternatives>)) == 1) &&
                std::is_constructible_v<T, T&&>
    std::variant<Alternatives...> wrap(T value) const
    {
        return std::variant<Alternatives...>(std::in_place_type<T>, std::move(value));
    }

    template <typename T>
        requires((std::size_t{0} + ... + std::size_t(std::same_as<T, Alternatives>)) == 1)
    const T* get_if(const std::variant<Alternatives...>& value) const noexcept
    {
        return std::get_if<T>(&value);
    }
};

/**
 * @brief Owns derived payloads through a base with a virtual destructor.
 * Access uses dynamic_cast and requires RTTI. A null pointer matches no case.
 * A value matching multiple registered base/derived cases is ambiguous.
 * No kind() method is needed; the binding owns the discriminator tags.
 */
template <typename Base>
struct tagged_storage<std::unique_ptr<Base>>
{
    template <typename T>
        requires std::derived_from<T, Base> && std::has_virtual_destructor_v<Base> &&
                 (!std::is_abstract_v<T>) && std::is_constructible_v<T, T&&>
    std::unique_ptr<Base> wrap(T value) const
    {
        return std::make_unique<T>(std::move(value));
    }

    template <typename T>
        requires std::derived_from<T, Base> && std::has_virtual_destructor_v<Base>
    const T* get_if(const std::unique_ptr<Base>& value) const noexcept
    {
        return dynamic_cast<const T*>(value.get());
    }
};
}  // namespace tiny_schema
