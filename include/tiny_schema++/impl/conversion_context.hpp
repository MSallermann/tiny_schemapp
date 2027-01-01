// SPDX-License-Identifier: MIT
// Copyright (c) 2027 Moritz Sallermann

#pragma once

/** @file
 * @brief Borrowed application options passed explicitly through conversion.
 */
#include "value_core.hpp"
#include <typeindex>

namespace tiny_schema
{
namespace detail
{
template <typename... Types>
inline constexpr bool distinct_context_types = true;

template <typename First, typename... Rest>
inline constexpr bool distinct_context_types<First, Rest...> =
    (!std::same_as<std::remove_cv_t<First>, std::remove_cv_t<Rest>> && ...) &&
    distinct_context_types<Rest...>;

/** @internal @brief Shared storage for the two directional context types. */
class ContextStorage
{
   public:
    ContextStorage() = default;

    // These contexts borrow their options. Options& can still bind const temporaries;
    // forwarding references let the constraint reject every rvalue before storing pointers.
    template <typename... Options>
        requires(sizeof...(Options) > 0 && (std::is_lvalue_reference_v<Options &&> && ...) &&
                 (!std::is_base_of_v<ContextStorage, std::remove_cvref_t<Options>> && ...))
    explicit ContextStorage(Options&&... options)
    {
        replace(options...);
    }

    /**
     * @brief Finds an option by its exact type, ignoring top-level const.
     * @return A borrowed const pointer, or nullptr when this type is absent.
     * No base-class conversions or implicit conversions are performed.
     */
    template <typename T>
    const std::remove_reference_t<T>* get_if() const
    {
        static_assert(std::is_object_v<T> && !std::is_volatile_v<T>,
                      "tiny_schema: context options must be non-volatile object types");
        if constexpr (std::is_object_v<T> && !std::is_volatile_v<T>)
            for (const auto& entry : entries_)
                if (entry.type == std::type_index(typeid(T)))
                    return static_cast<const T*>(entry.value);
        return nullptr;
    }

   protected:
    template <typename... Options>
    void replace(Options&... options)
    {
        constexpr bool objects =
            ((std::is_object_v<Options> && !std::is_volatile_v<Options>) && ...);
        static_assert(objects, "tiny_schema: context options must be non-volatile object types");
        static_assert(
            distinct_context_types<Options...>,
            "tiny_schema: a conversion context cannot contain the same option type twice");
        if constexpr (objects && distinct_context_types<Options...>)
        {
            auto add = [this](const auto& option)
            {
                const Entry replacement{
                    std::type_index(typeid(std::remove_cvref_t<decltype(option)>)),
                    std::addressof(option)};
                for (auto& entry : entries_)
                    if (entry.type == replacement.type)
                    {
                        entry = replacement;
                        return;
                    }
                entries_.push_back(replacement);
            };
            (add(options), ...);
        }
    }

   private:
    struct Entry
    {
        std::type_index type;
        const void* value;
    };
    std::vector<Entry> entries_;
};
}  // namespace detail

/**
 * @brief Per-call, read-only access to application-owned loading options.
 *
 * Construct with zero or more lvalue option objects of distinct types. Options
 * are borrowed, never copied; temporaries are rejected. They must outlive the
 * context, its copies, and all conversions using them. get_if<T>() returns a
 * const pointer or nullptr. Copying a context copies only its borrowed handles.
 *
 * Pass to get/as, from_config, or toml::load. Bindings and supplied containers
 * forward it to readers accepting const ReadContext&. Custom readers must
 * explicitly forward it when delegating. Configs, values, and bindings do not
 * retain the context. Validation and defaults are independent of this context.
 * @code
 * LoadOptions options{base_directory};
 * ReadContext context{options};
 * auto settings = binding.from_config(config, context);
 * @endcode
 */
class ReadContext : public detail::ContextStorage
{
   public:
    using detail::ContextStorage::ContextStorage;

    /** @brief Returns a borrowed const option pointer by exact type, or nullptr if absent. */
    template <typename T>
    const std::remove_reference_t<T>* get_if() const
    {
        return detail::ContextStorage::get_if<T>();
    }

    /**
     * @brief Copies this context, adding or replacing borrowed options by type.
     * @return An independent set of handles; the original context is unchanged.
     * Replacement objects must outlive the returned context and its uses. Use a
     * child context to override one subtree's options while retaining other services.
     */
    template <typename... Options>
        requires(std::is_lvalue_reference_v<Options &&> && ...)
    ReadContext with(Options&&... options) const
    {
        // Overrides borrow options too, so the lvalue constraint also applies to child contexts.
        auto result = *this;
        result.replace(options...);
        return result;
    }
};

/**
 * @brief Per-call, read-only access to application-owned serialization options.
 *
 * Shares ReadContext's borrowing and exact-type lookup rules. Pass to to_value,
 * to_config, or TOML writers. Nested bindings and supplied containers forward it
 * to writers accepting const WriteContext&. Ordinary writers remain supported.
 * The application defines representations and any external resources; the
 * library only transports options. Each concurrent export can use its own context.
 */
class WriteContext : public detail::ContextStorage
{
   public:
    using detail::ContextStorage::ContextStorage;

    /** @brief Returns a borrowed const option pointer by exact type, or nullptr if absent. */
    template <typename T>
    const std::remove_reference_t<T>* get_if() const
    {
        return detail::ContextStorage::get_if<T>();
    }

    /**
     * @brief Copies this context, adding or replacing borrowed options by type.
     * @return An independent set of handles; the original context is unchanged.
     * Replacement objects must outlive the returned context and its uses. Use a
     * child context to override one subtree's options while retaining other services.
     */
    template <typename... Options>
        requires(std::is_lvalue_reference_v<Options &&> && ...)
    WriteContext with(Options&&... options) const
    {
        // Overrides borrow options too, so the lvalue constraint also applies to child contexts.
        auto result = *this;
        result.replace(options...);
        return result;
    }
};
}  // namespace tiny_schema
