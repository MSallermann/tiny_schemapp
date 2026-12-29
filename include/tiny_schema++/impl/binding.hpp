// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

#include "binding_values.hpp"
#include <iterator>

namespace tiny_schema
{
// Explicit, local mappings. Callbacks are owned by the binding and must be copyable.
template <typename T>
class RecordBinding
{
   public:
    using value_type = T;

    template <typename Getter>
    RecordBinding& field(Field declaration, Getter getter)
    {
        auto candidate = schema_;
        candidate.fields.push_back(declaration);
        candidate.validate();
        Access access;
        access.get = [getter](const T& value) { return to_value(std::invoke(getter, value)); };
        using Reference = std::invoke_result_t<Getter&, T&>;
        using Member = std::remove_cvref_t<Reference>;
        if constexpr (std::is_lvalue_reference_v<Reference> &&
                      std::is_assignable_v<Reference, Member> && detail::binding_readable<Member>)
        {
            access.set = [getter, name = declaration.m_name](T& value, const Config& config)
            {
                if (config.contains(name))
                    std::invoke(getter, value) =
                        detail::read_binding_value<Member>(config.at(name), name);
            };
        }
        accessors_.push_back(std::move(access));
        schema_ = std::move(candidate);
        return *this;
    }

    template <typename Getter, typename Setter>
        requires std::invocable<Setter&, T&,
                                std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>>
    RecordBinding& field(Field declaration, Getter getter, Setter setter)
    {
        using Member = std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>;
        std::function<void(T&, const Config&)> assign =
            [setter = std::move(setter), name = declaration.m_name](T& value,
                                                                    const Config& config) mutable
        {
            if (config.contains(name))
                std::invoke(setter, value,
                            detail::read_binding_value<Member>(config.at(name), name));
        };
        field(std::move(declaration), std::move(getter));
        accessors_.back().set = std::move(assign);
        return *this;
    }

    // Supply a local child binding when the domain type has no conversion methods.
    template <typename U, typename Getter, typename Setter>
        requires std::invocable<Setter&, T&,
                                std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>>
    RecordBinding& field(Field declaration, Getter getter, Setter setter, RecordBinding<U> binding)
    {
        using Member = std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>;
        using Leaf = detail::ChildBindingValues<RecordBinding<U>>;
        static_assert(detail::binding_readable<Member, Leaf>,
                      "The child binding must match the field's domain element type");
        std::function<void(T&, const Config&)> assign =
            [binding, setter = std::move(setter), name = declaration.m_name](
                T& value, const Config& config) mutable
        {
            if (config.contains(name))
                std::invoke(
                    setter, value,
                    detail::read_binding_value<Member>(config.at(name), name, Leaf{binding}));
        };
        field(std::move(declaration), [binding, getter = std::move(getter)](const T& value)
              { return detail::write_bound_value(std::invoke(getter, value), binding); });
        accessors_.back().set = std::move(assign);
        return *this;
    }

    template <typename Member, typename Owner, typename U>
        requires std::is_assignable_v<Member&, Member>
    RecordBinding& field(Field declaration, Member Owner::* member, RecordBinding<U> binding)
    {
        return field(
            std::move(declaration), member, [member](T& value, Member child)
            { value.*member = std::move(child); }, std::move(binding));
    }

    template <typename Member, typename Owner>
    RecordBinding& field(Field declaration, Member Owner::* member, std::size_t index)
    {
        return field(std::move(declaration),
                     [member, index](auto& value) -> decltype(auto)
                     {
                         auto& elements = value.*member;
                         if (index >= std::size(elements))
                             throw Error("Binding field index is outside the member's bounds");
                         return elements[index];
                     });
    }

    RecordBinding& construct(std::function<T(const Config&)> constructor)
    {
        if (!constructor)
            throw Error("A binding constructor cannot be empty");
        constructor_ = std::move(constructor);
        return *this;
    }

    Schema schema() const
    {
        return schema_;
    }

    T from_config(const Config& config) const
    {
        const Config validated(config.values(), schema_);
        if (constructor_)
            return constructor_(validated);
        if constexpr (std::default_initializable<T>)
        {
            for (const auto& access : accessors_)
                if (!access.set)
                    throw Error(
                        "A record binding with fields that cannot be assigned automatically "
                        "needs a construct callback");
            T value{};
            for (const auto& access : accessors_) access.set(value, validated);
            return value;
        }
        else
        {
            throw Error(
                "A record binding without a default constructor needs a construct callback");
        }
    }

    Config to_config(const T& value) const
    {
        auto payload = make_table({});
        for (std::size_t i = 0; i < accessors_.size(); ++i)
            payload.emplace(schema_.fields[i].m_name, accessors_[i].get(value));
        return Config(payload, schema_);
    }

   private:
    struct Access
    {
        std::function<Value(const T&)> get;
        std::function<void(T&, const Config&)> set;
    };
    Schema schema_;
    std::vector<Access> accessors_;
    std::function<T(const Config&)> constructor_;
};

template <typename T>
RecordBinding<T> bind()
{
    return {};
}

template <typename Base>
class TaggedBinding
{
    static_assert(std::has_virtual_destructor_v<Base>,
                  "A tagged binding base must have a virtual destructor");

   public:
    explicit TaggedBinding(std::string discriminator) : discriminator_(std::move(discriminator))
    {
        if (discriminator_.empty())
            throw Error("A tagged table discriminator cannot be empty");
    }

    template <std::derived_from<Base> T>
    TaggedBinding& add_case(std::string tag, RecordBinding<T> binding)
    {
        // Reuse the schema's checks for duplicate tags and discriminator ownership.
        auto candidate =
            cases_.empty() ? Schema::Tagged(discriminator_, {{tag, binding.schema()}}) : schema();
        if (!cases_.empty())
            candidate.add_case(tag, binding.schema());
        candidate.validate();
        cases_.emplace(
            std::move(tag),
            Case{binding.schema(), [binding](const Config& config) -> std::unique_ptr<Base>
                 { return std::make_unique<T>(binding.from_config(config)); },
                 [binding](const Base& value)
                 {
                     const auto* concrete = dynamic_cast<const T*>(&value);
                     if (!concrete)
                         throw Error("Tagged binding kind does not match the concrete type");
                     return binding.to_config(*concrete);
                 }});
        return *this;
    }

    Schema schema() const
    {
        std::unordered_map<std::string, Schema> alternatives;
        for (const auto& [tag, entry] : cases_) alternatives.emplace(tag, entry.payload);
        return Schema::Tagged(discriminator_, alternatives);
    }

    std::unique_ptr<Base> from_config(const Config& config) const
    {
        const auto tag = config.get_single<std::string>(discriminator_);
        const auto& entry = find_case(tag);
        auto payload = config.values();
        payload.erase(discriminator_);
        return entry.construct(Config(payload, entry.payload));
    }

    Config to_config(const Base& value) const
    {
        const std::string tag{value.kind()};
        auto payload = find_case(tag).serialize(value).values();
        payload.emplace(discriminator_, to_value(tag));
        return Config(payload, schema());
    }

   private:
    struct Case
    {
        Schema payload;
        std::function<std::unique_ptr<Base>(const Config&)> construct;
        std::function<Config(const Base&)> serialize;
    };

    const Case& find_case(const std::string& tag) const
    {
        const auto it = cases_.find(tag);
        if (it == cases_.end())
            throw Error("Unknown tag '" + tag + "' for discriminator '" + discriminator_ + "'");
        return it->second;
    }

    std::string discriminator_;
    std::unordered_map<std::string, Case> cases_;
};

template <typename Base>
TaggedBinding<Base> tagged(std::string discriminator)
{
    return TaggedBinding<Base>(std::move(discriminator));
}
}  // namespace tiny_schema
