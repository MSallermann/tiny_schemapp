// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Explicit record and tagged bindings that pair schemas with object conversion.
 */
#include "default_value_converters.hpp"
#include <iterator>

namespace tiny_schema
{
/**
 * @brief Explicit payload schema and bidirectional conversion for a record type.
 *
 * Create with bind<T>(), then declare named fields. Without construct(), loading
 * creates T{} and assigns writable fields in declaration order; mapping uses names,
 * not constructor argument positions. Missing optional fields retain C++ defaults.
 * Callbacks and converters are owned by value and must be copyable; captured
 * references must remain valid. No global registration occurs. read()/write()
 * also make the binding a converter for nested fields and Config::get<T>().
 */
template <typename T>
class RecordBinding
{
   public:
    using value_type = T;

    /**
     * @brief Declares a field using a member pointer or getter and default conversion.
     *
     * The getter must read from const T&. If invocation on T& yields an assignable
     * reference with a reader, loading assigns through it automatically. Otherwise
     * this is a serialization-only field and loading requires construct().
     * @throws Error If the resulting schema declaration is invalid.
     */
    template <typename Getter>
    RecordBinding& field(Field declaration, Getter getter)
    {
        using Reference = std::invoke_result_t<Getter&, T&>;
        using Member = std::remove_cvref_t<Reference>;
        Access access;
        access.get = [getter](const T& value)
        { return converter<Member>{}.write(std::invoke(getter, value)); };
        if constexpr (std::is_lvalue_reference_v<Reference> &&
                      std::is_assignable_v<Reference, Member> &&
                      ValueConverterFor<converter<Member>, Member>)
        {
            access.set = [getter, name = declaration.m_name](T& value, const Config& config)
            {
                if (config.contains(name))
                    std::invoke(getter, value) = config.get<Member>(name);
            };
        }
        return add_field(std::move(declaration), std::move(access));
    }

    /**
     * @brief Binds a property using the getter's value type and its default converter.
     *
     * The setter is invoked as setter(T&, converted_value), or as a member function
     * taking the value. Its return value is ignored. Missing optional fields skip it.
     */
    template <typename Getter, typename Setter>
        requires std::invocable<Setter&, T&,
                                std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>>
    RecordBinding& field(Field declaration, Getter getter, Setter setter)
    {
        using Member = std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>;
        return field(std::move(declaration), std::move(getter), std::move(setter),
                     converter<Member>{});
    }

    /**
     * @brief Binds a property using an owned local converter for reading and writing.
     *
     * A converter for the entire property takes precedence over recursive element
     * conversion. Record and tagged bindings can be supplied as converters too.
     */
    template <typename Getter, typename Setter, typename Conversion>
        requires std::invocable<Setter&, T&,
                                std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>>
    RecordBinding& field(Field declaration, Getter getter, Setter setter, Conversion conversion)
    {
        using Member = std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>;
        Access access;
        access.get = [conversion, getter = std::move(getter)](const T& value)
        { return to_value(std::invoke(getter, value), conversion); };
        access.set = [conversion, setter = std::move(setter), name = declaration.m_name](
                         T& value, const Config& config) mutable
        {
            if (config.contains(name))
                std::invoke(setter, value, config.get<Member>(name, conversion));
        };
        return add_field(std::move(declaration), std::move(access));
    }

    /// @brief Binds a writable member with an explicit local converter.
    template <typename Member, typename Owner, typename Conversion>
        requires std::is_assignable_v<Member&, Member> && detail::ReadableAs<Member, Conversion> &&
                 detail::WritableAs<Member, Conversion>
    RecordBinding& field(Field declaration, Member Owner::* member, Conversion conversion)
    {
        return field(
            std::move(declaration), member, [member](T& value, Member child)
            { value.*member = std::move(child); }, std::move(conversion));
    }

    /// @brief Binds one indexed member element; both directions check bounds.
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

    /**
     * @brief Replaces automatic field assignment with a custom constructor callback.
     *
     * The callback receives a Config validated against this binding's schema and
     * returns T. Use for immutable or non-default-constructible records. Getters
     * still define serialization. The callback must not retain config references.
     * @throws Error If the supplied callback is empty.
     */
    RecordBinding& construct(std::function<T(const Config&)> constructor)
    {
        if (!constructor)
            throw Error("A binding constructor cannot be empty");
        constructor_ = std::move(constructor);
        return *this;
    }

    /**
     * @brief Adds a cross-field check to the payload schema and returns this binding.
     *
     * The callback receives normalized values after defaults and nested validation.
     * It runs when the schema is used, including from_config() and to_config().
     * Throw to reject a config; schema validation preserves the cause inside Error.
     * Callbacks are owned, must be copyable, and must tolerate repeated validation.
     * @throws Error If the callback is empty.
     */
    RecordBinding& add_validator(std::function<void(const Config&)> validator)
    {
        schema_.add_validator(std::move(validator));
        return *this;
    }

    /// @brief Normalizes the borrowed table directly, then constructs the record.
    T read(ValueView view) const
    {
        view.as_table();
        const Config validated(view.value().get<TableValue>(), schema_, std::string{view.path()});
        return construct_normalized(validated);
    }

    /// @brief Converter entry point: returns the validated payload as an owned Value.
    Value write(const T& value) const
    {
        return Value{to_config(value).values()};
    }

    /// @brief Returns a copy of the payload schema built from the field declarations.
    Schema schema() const
    {
        return schema_;
    }

    /**
     * @brief Validates and constructs a record without changing the source config.
     * @throws Error On validation failure or when automatic construction is
     *               unavailable and no construct() callback was supplied.
     * @note User callback exceptions may propagate unchanged.
     */
    T from_config(const Config& config) const
    {
        const Config validated(config.values(), schema_);
        return construct_normalized(validated);
    }

    /// @brief Serializes every declared field and validates the resulting payload.
    Config to_config(const T& value) const
    {
        return Config(serialize_fields(value), schema_);
    }

   private:
    /**
     * @internal
     * @brief Constructs from this binding's already-normalized payload.
     * TaggedBinding uses this after validating the selected schema, so callbacks
     * and defaults are applied only once per tagged conversion.
     */
    T construct_normalized(const Config& validated) const
    {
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

    /** @internal @brief Collects getter output; the owning binding validates it once. */
    TableValue serialize_fields(const T& value) const
    {
        TableValue payload;
        payload.reserve(accessors_.size());
        for (std::size_t i = 0; i < accessors_.size(); ++i)
            payload.emplace(schema_.fields[i].m_name, accessors_[i].get(value));
        return payload;
    }

    /** @internal @brief Stores the getter and optional assignment operation for one field. */
    struct Access
    {
        std::function<Value(const T&)> get;
        std::function<void(T&, const Config&)> set;
    };
    /** @internal @brief Checks a candidate declaration before changing the binding. */
    RecordBinding& add_field(Field declaration, Access access)
    {
        auto candidate = schema_;
        candidate.fields.push_back(std::move(declaration));
        candidate.validate();
        accessors_.push_back(std::move(access));
        schema_ = std::move(candidate);
        return *this;
    }

    template <typename Base>
        requires std::has_virtual_destructor_v<Base>
    friend class TaggedBinding;

    Schema schema_;
    std::vector<Access> accessors_;
    std::function<T(const Config&)> constructor_;
};

/**
 * @brief Starts a local record binding; T needs no tiny_schema methods.
 * @code
 * auto point = bind<Point>()
 *     .field(Field::Float("x"), &Point::x)
 *     .field(Field::Float("y"), &Point::y);
 * @endcode
 */
template <typename T>
RecordBinding<T> bind()
{
    return {};
}

/**
 * @brief Explicit tagged union of payload bindings for a polymorphic base.
 *
 * The binding owns the discriminator; concrete bindings remain payload-only.
 * Base must have a virtual destructor and kind() returning a string-like tag.
 * Serialization checks the concrete type with dynamic_cast, requiring RTTI.
 * read()/write() implement the converter contract for std::unique_ptr<Base>.
 */
template <typename Base>
    requires std::has_virtual_destructor_v<Base>
class TaggedBinding
{
   public:
    /// @brief Chooses the discriminator field; an empty name throws Error.
    explicit TaggedBinding(std::string discriminator) : discriminator_(std::move(discriminator))
    {
        if (discriminator_.empty())
            throw Error("A tagged table discriminator cannot be empty");
        schema_.tagged = TaggedTableType{discriminator_, {}};
    }

    /**
     * @brief Adds an owned payload binding for a derived type and its tag.
     * @throws Error For duplicate tags or invalid schemas, including payloads
     *               that declare the discriminator themselves.
     */
    template <std::derived_from<Base> T>
    TaggedBinding& add_case(std::string tag, RecordBinding<T> binding)
    {
        // Reuse the schema's checks for duplicate tags and discriminator ownership.
        auto candidate = schema_;
        candidate.add_case(tag, binding.schema());
        candidate.validate();
        cases_.emplace(
            std::move(tag),
            Case{[binding](const Config& config) -> std::unique_ptr<Base>
                 { return std::make_unique<T>(binding.construct_normalized(config)); },
                 [binding](const Base& value)
                 {
                     const auto* concrete = dynamic_cast<const T*>(&value);
                     if (!concrete)
                         throw Error("Tagged binding kind does not match the concrete type");
                     return binding.serialize_fields(*concrete);
                 }});
        schema_ = std::move(candidate);
        return *this;
    }

    /**
     * @brief Adds a check of the discriminator and selected normalized payload.
     *
     * Runs after the selected case's schema validators during loading, saving,
     * and direct use of schema(). Callbacks are owned and must be copyable and
     * safe to run repeatedly. Throw to reject a config through the Error mechanism.
     * @throws Error If the callback is empty.
     */
    TaggedBinding& add_validator(std::function<void(const Config&)> validator)
    {
        schema_.add_validator(std::move(validator));
        return *this;
    }

    /// @brief Returns a Schema::Tagged describing the discriminator and all cases.
    Schema schema() const
    {
        require_cases();
        auto result = schema_;
        // Alternatives are mutable public schemas. Export independent case records
        // so editing their fields does not change this binding's assembled schema.
        for (auto& [tag, alternative] : result.tagged->alternatives)
            alternative = std::make_shared<Schema>(*alternative);
        return result;
    }

    /**
     * @brief Dispatches by tag and constructs an owned concrete value.
     *
     * Validates the selected schema once, then removes the discriminator before
     * constructing the payload. The source config is unchanged.
     * @throws Error For missing/invalid/unknown tags or invalid payloads.
     */
    std::unique_ptr<Base> from_config(const Config& config) const
    {
        require_cases();
        return construct_normalized(Config(config.values(), schema_));
    }

    /// @brief Converter entry point for an owning polymorphic value from a table.
    std::unique_ptr<Base> read(ValueView view) const
    {
        require_cases();
        view.as_table();
        return construct_normalized(
            Config(view.value().get<TableValue>(), schema_, std::string{view.path()}));
    }

    /// @brief Serializes an owned polymorphic value; a null pointer throws Error.
    Value write(const std::unique_ptr<Base>& value) const
    {
        if (!value)
            throw Error("Cannot serialize a null tagged value");
        return Value{to_config(*value).values()};
    }

    /**
     * @brief Selects by kind(), serializes the payload, and adds the discriminator.
     * @throws Error For unknown tags, a tag/concrete-type mismatch, or invalid data.
     */
    Config to_config(const Base& value) const
    {
        const std::string tag{value.kind()};
        auto payload = find_case(tag).serialize(value);
        payload.emplace(discriminator_, to_value(tag));
        return Config(payload, schema_);
    }

   private:
    /** @internal @brief Removes the discriminator from an owned normalized table without copying.
     */
    std::unique_ptr<Base> construct_normalized(Config validated) const
    {
        const auto tag = validated.get<std::string>(discriminator_);
        const auto& entry = find_case(tag);
        auto payload = std::move(validated).values();
        payload.erase(discriminator_);
        return entry.construct(Config(std::move(payload)));
    }

    /** @internal @brief Rejects an incomplete tagged binding before schema use. */
    void require_cases() const
    {
        if (cases_.empty())
            throw Error("A tagged table needs at least one alternative");
    }

    /** @internal @brief Couples construction to unvalidated field output for one case. */
    struct Case
    {
        std::function<std::unique_ptr<Base>(const Config&)> construct;
        std::function<TableValue(const Base&)> serialize;
    };

    /** @internal @brief Finds the case or reports an unknown discriminator value. */
    const Case& find_case(const std::string& tag) const
    {
        const auto it = cases_.find(tag);
        if (it == cases_.end())
            throw Error("Unknown tag '" + tag + "' for discriminator '" + discriminator_ + "'");
        return it->second;
    }

    std::string discriminator_;
    std::unordered_map<std::string, Case> cases_;
    Schema schema_;
};

/// @brief Starts a tagged binding; add concrete payloads with add_case().
template <typename Base>
TaggedBinding<Base> tagged(std::string discriminator)
{
    return TaggedBinding<Base>(std::move(discriminator));
}
}  // namespace tiny_schema
