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
    // std::any requires copying, not moving; preserve support for explicitly deleted moves.
    template <typename T>
        requires std::is_copy_constructible_v<T>
    std::any wrap(T value) const
    {
        // Copy when moving is unavailable or may throw and a copy is available.
        return std::any(std::in_place_type<T>, std::move_if_noexcept(value));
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
    // A copy-only alternative can still be placed in its variant slot.
    template <typename T>
        requires((std::size_t{0} + ... + std::size_t(std::same_as<T, Alternatives>)) == 1) &&
                (std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>)
    std::variant<Alternatives...> wrap(T value) const
    {
        // Do not force a deleted move when constructing the selected alternative.
        return std::variant<Alternatives...>(std::in_place_type<T>, std::move_if_noexcept(value));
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
    // Allocating a concrete polymorphic case only needs one usable copy or move constructor.
    template <typename T>
        requires std::derived_from<T, Base> && std::has_virtual_destructor_v<Base> &&
                 (!std::is_abstract_v<T>) &&
                 (std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>)
    std::unique_ptr<Base> wrap(T value) const
    {
        // Preserve the copy fallback when transferring the by-value payload into owned storage.
        return std::make_unique<T>(std::move_if_noexcept(value));
    }

    template <typename T>
        requires std::derived_from<T, Base> && std::has_virtual_destructor_v<Base>
    const T* get_if(const std::unique_ptr<Base>& value) const noexcept
    {
        return dynamic_cast<const T*>(value.get());
    }
};
}  // namespace tiny_schema
