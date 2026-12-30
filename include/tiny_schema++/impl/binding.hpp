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
namespace detail
{
/** @internal @brief A new declaration or the name of a field in an existing schema. */
struct BindingField
{
    std::variant<Field, std::string> source;

    BindingField(Field field) : source(std::move(field)) {}
    BindingField(std::string name) : source(std::move(name)) {}
    BindingField(const char* name) : source(std::string{name}) {}
    BindingField(std::string_view name) : source(std::string{name}) {}

    const std::string& name() const
    {
        if (const auto* field = std::get_if<Field>(&source))
            return field->m_name;
        return std::get<std::string>(source);
    }
};

// Only these default container converters preserve an array's element schema.
// Other converters keep their independent validation boundary.
template <typename T>
struct BindingSequence
{
};
template <typename T, typename Allocator>
struct BindingSequence<std::vector<T, Allocator>>
{
    using element_type = T;
};
template <typename T, std::size_t N>
struct BindingSequence<std::array<T, N>>
{
    using element_type = T;
};
}  // namespace detail

/**
 * @brief Explicit payload schema and bidirectional conversion for a record type.
 *
 * Create with bind<T>(), then declare named fields, or use bind<T>(schema)
 * and map existing fields by name. Without construct(), loading
 * creates T{} and assigns writable fields in declaration order; mapping uses names,
 * not constructor argument positions. Missing optional fields retain C++ defaults.
 * Callbacks and converters are owned by value and must be copyable; captured
 * references must remain valid. No global registration occurs. read()/write()
 * also make the binding a converter for nested fields and Config::get<T>().
 * @tparam T Application record type; no inheritance or schema methods are required.
 *
 * Choose field(declaration, member) for direct storage, field(declaration, getter,
 * setter) for properties, and a converter overload for application-specific value
 * representations. Each declaration's name is its config key; the C++ member name
 * is independent. Fields can also name an existing schema declaration.
 * When no default converter exists, recursive members use this binding through the
 * ordinary container converters. Explicit converters take precedence.
 * Automatic recursion through vectors and fixed arrays reuses normalized child
 * values when their references resolve to this schema. Other schemas and explicit
 * converters retain their own validation; construct() retains its owning Config.
 * Fluent methods mutate this binding and return a reference to it.
 */
template <typename T>
class RecordBinding
{
   public:
    using value_type = T;

    RecordBinding() = default;

    /**
     * @brief Maps an existing table schema, including its named definitions.
     * Use field("name", accessor...) to reuse declarations without duplicating them.
     * The complete schema is checked immediately, including reference termination.
     * Tagged roots need a tagged binding or a custom converter instead.
     */
    explicit RecordBinding(Schema schema) : schema_(std::move(schema))
    {
        schema_.validate();
        if (schema_.tagged)
            throw Error("A record binding needs a field-based table schema");
    }

    /**
     * @brief Declares a field using a member pointer or getter and default conversion.
     * @tparam Getter Member pointer or copyable callable, inferred from getter.
     * @param declaration New Field declaration, or a name in the supplied schema.
     * @param getter Member pointer or callable accepting const T& when writing.
     *               Its value type, with references and cv-qualifiers removed,
     *               selects converter<Member>, falling back to this binding for recursion.
     * @return This binding, for further field declarations or validators.
     *
     * A writable member pointer supports both directions. A callable also supports
     * automatic loading if invoking it on T& returns an assignable lvalue reference
     * and its value type has a default or recursive converter. A getter returning
     * a value or a const reference supports serialization; supply construct() to
     * load a record containing such a field, or use the getter/setter overload.
     *
     * Loading without construct() starts with T{}, then assigns present fields by
     * their declared names. An absent optional field keeps its C++ initial value;
     * a schema default counts as present. Writing always invokes every getter.
     * The getter is stored by value and must be callable on a const record.
     * @throws Error If adding the declaration produces an invalid schema, including
     *               a duplicate name. Accessors are not invoked by field().
     * @code
     * struct Settings { int steps = 10; };
     * auto settings = bind<Settings>()
     *     .field(Field::Int("iterations").min(0), &Settings::steps);
     * // The config key is "iterations"; the member is Settings::steps.
     *
     * // A reference-returning getter can provide the same writable access:
     * auto indirect = bind<Settings>().field(
     *     Field::Int("iterations"),
     *     [](auto& value) -> auto& { return value.steps; });
     * @endcode
     */
    template <typename Getter>
    RecordBinding& field(detail::BindingField declaration, Getter getter)
    {
        using Reference = std::invoke_result_t<Getter&, T&>;
        using Member = std::remove_cvref_t<Reference>;
        Access access;
        access.get =
            [getter, name = declaration.name()](const T& value, const RecordBinding& binding)
        {
            if constexpr (detail::WritableAs<Member, converter<Member>>)
                return to_value(std::invoke(getter, value));
            else
                return to_value(std::invoke(getter, value),
                                binding.template recursive_conversion<Member>(name));
        };
        if constexpr (std::is_lvalue_reference_v<Reference> &&
                      std::is_assignable_v<Reference, Member> &&
                      (detail::ReadableAs<Member, converter<Member>> ||
                       detail::ReadableAs<Member, RecordBinding>))
        {
            access.set = [getter, name = declaration.name()](T& value, const TableView& config,
                                                             const RecordBinding& binding)
            {
                if (config.contains(name))
                {
                    if constexpr (detail::ReadableAs<Member, converter<Member>>)
                        std::invoke(getter, value) = config[name].template as<Member>();
                    else
                        std::invoke(getter, value) = config[name].template as<Member>(
                            binding.template recursive_conversion<Member>(name));
                }
            };
        }
        return add_field(std::move(declaration), std::move(access));
    }

    /**
     * @brief Binds a property using the getter's value type and its default converter.
     * @tparam Getter Copyable getter callable or const member-function pointer.
     * @tparam Setter Copyable setter callable or member-function pointer.
     * @param declaration New Field declaration, or a name in the supplied schema.
     * @param getter Invoked on const T& during serialization; its unqualified return
     *               type selects the value type and converter<Member>.
     * @param setter Invoked on T& and the converted value during automatic loading.
     * @return This binding, for chaining.
     *
     * The setter is invoked as setter(T&, converted_value), or as a member function
     * taking the value. Its return value is ignored. Missing optional fields skip it.
     * Setters run in declaration order after validation and default insertion;
     * construct() replaces this automatic assignment process entirely.
     * Both callbacks are stored by value. Exceptions they throw during conversion
     * may propagate unchanged when calling the binding directly.
     * @throws Error If the resulting schema declaration is invalid.
     * @code
     * struct Thermostat {
     *     double temperature() const { return kelvin; }
     *     void set_temperature(double value) { kelvin = value; }
     *     double kelvin = 300.0;
     * };
     * auto thermostat = bind<Thermostat>().field(
     *     Field::Float("temperature").greater_than(0.0),
     *     &Thermostat::temperature, &Thermostat::set_temperature);
     * @endcode
     */
    template <typename Getter, typename Setter>
        requires std::invocable<Setter&, T&,
                                std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>>
    RecordBinding& field(detail::BindingField declaration, Getter getter, Setter setter)
    {
        using Member = std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>;
        if constexpr (ValueConverterFor<converter<Member>, Member>)
            return field(std::move(declaration), std::move(getter), std::move(setter),
                         converter<Member>{});
        else
        {
            Access access;
            access.get = [getter = std::move(getter), name = declaration.name()](
                             const T& value, const RecordBinding& binding)
            {
                return to_value(std::invoke(getter, value),
                                binding.template recursive_conversion<Member>(name));
            };
            access.set =
                [setter = std::move(setter), name = declaration.name()](
                    T& value, const TableView& config, const RecordBinding& binding) mutable
            {
                if (config.contains(name))
                    std::invoke(setter, value,
                                config[name].template as<Member>(
                                    binding.template recursive_conversion<Member>(name)));
            };
            return add_field(std::move(declaration), std::move(access));
        }
    }

    /**
     * @brief Binds a property using an owned local converter for reading and writing.
     * @tparam Getter Copyable getter accepting const T&.
     * @tparam Setter Copyable setter accepting T& and the getter's value type.
     * @tparam Conversion Copyable conversion policy, inferred from conversion.
     * @param declaration New Field for the serialized value, or an existing field name.
     * @param getter Provides the application value to serialize.
     * @param setter Receives the converted application value when the key is present.
     * @param conversion Reader and writer for the complete property, or an element
     *                   converter composed through supported arrays and maps.
     * @return This binding, for chaining.
     *
     * A converter for the entire property takes precedence over recursive element
     * conversion. Record and tagged bindings can be supplied as converters too.
     * The binding owns copies of all three objects; reference captures must outlive
     * it. The field schema and the converter's own validation both apply. As with
     * the default-converter setter overload, construct() bypasses the setter.
     * @throws Error If the resulting schema declaration is invalid. Converters and
     *               accessors run only when reading or writing a record.
     * @code
     * struct Length { double metres; };
     * struct Segment { Length length{1.0}; };
     * auto length = make_converter<Length>(
     *     [](ValueView value) { return Length{value.as<double>()}; },
     *     [](const Length& value) { return to_value(value.metres); });
     * auto segment = bind<Segment>().field(
     *     Field::Float("length").min(0.0),
     *     [](const Segment& value) { return value.length; },
     *     [](Segment& value, Length length) { value.length = length; }, length);
     * @endcode
     */
    template <typename Getter, typename Setter, typename Conversion>
        requires std::invocable<Setter&, T&,
                                std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>>
    RecordBinding& field(detail::BindingField declaration, Getter getter, Setter setter,
                         Conversion conversion)
    {
        using Member = std::remove_cvref_t<std::invoke_result_t<Getter&, const T&>>;
        Access access;
        access.get = [conversion, getter = std::move(getter)](const T& value, const RecordBinding&)
        { return to_value(std::invoke(getter, value), conversion); };
        access.set = [conversion, setter = std::move(setter), name = declaration.name()](
                         T& value, const TableView& config, const RecordBinding&) mutable
        {
            if (config.contains(name))
                std::invoke(setter, value, config[name].template as<Member>(conversion));
        };
        return add_field(std::move(declaration), std::move(access));
    }

    /**
     * @brief Binds a writable data member with a local conversion policy.
     * @tparam Member Member value type, inferred from the member pointer.
     * @tparam Owner Class declaring the member; T or an accessible base of T.
     * @tparam Conversion Copyable policy supporting reads and writes for Member,
     *                    directly or through supported container composition.
     * @param declaration New Field for the serialized value, or an existing field name.
     * @param member Writable data-member pointer. Reading assigns the converted
     *               value to this member; writing borrows it from const T&.
     * @param conversion Local converter or binding, copied into this binding.
     * @return This binding, for chaining.
     *
     * Use this overload to adapt an external domain type without changing that
     * type or specializing converter<T>. For a container member, an element
     * binding can be supplied and is applied recursively. Absent optional entries
     * retain the member's initial value; schema defaults are assigned normally.
     * @throws Error If the resulting schema declaration is invalid.
     * @code
     * struct Child { int count = 0; };
     * struct Parent { Child child; };
     * auto child = bind<Child>().field(Field::Int("count"), &Child::count);
     * auto parent = bind<Parent>().field(
     *     Field::Table("child", child.schema()), &Parent::child, child);
     * @endcode
     */
    template <typename Member, typename Owner, typename Conversion>
        requires std::is_assignable_v<Member&, Member> && detail::ReadableAs<Member, Conversion> &&
                 detail::WritableAs<Member, Conversion>
    RecordBinding& field(detail::BindingField declaration, Member Owner::* member,
                         Conversion conversion)
    {
        return field(
            std::move(declaration), member, [member](T& value, Member child)
            { value.*member = std::move(child); }, std::move(conversion));
    }

    /**
     * @brief Maps one named config field to an element of an indexed data member.
     * @tparam Member Member container type, inferred from member.
     * @tparam Owner Class declaring the member; T or an accessible base of T.
     * @param declaration New Field for this element, or an existing field name.
     * @param member Pointer to a member supporting std::size() and operator[].
     * @param index Zero-based element position, captured by value.
     * @return This binding, for chaining.
     *
     * Works with C arrays, std::array, std::vector, and compatible application
     * containers. The element uses its default converter. Automatic loading needs
     * a writable lvalue element; the container must already be large enough in
     * T{}. The binding never resizes it. Serialization also checks the actual size.
     * A getter/setter overload can provide custom resizing or element conversion.
     * @throws Error When adding an invalid declaration. Reading or writing throws
     *               Error if index is outside the member's current bounds.
     * @code
     * struct Frame { int atoms[3]{}; };
     * auto frame = bind<Frame>()
     *     .field(Field::Int("i").min(0), &Frame::atoms, 0)
     *     .field(Field::Int("j").min(0), &Frame::atoms, 1)
     *     .field(Field::Int("k").min(0), &Frame::atoms, 2);
     * @endcode
     */
    template <typename Member, typename Owner>
    RecordBinding& field(detail::BindingField declaration, Member Owner::* member,
                         std::size_t index)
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
     * @param constructor Copyable callable receiving const Config& and returning T.
     *                    Replaces any previously installed constructor.
     * @return This binding, for chaining.
     *
     * The callback receives a Config validated against this binding's schema and
     * returns T. Use for immutable or non-default-constructible records. Getters
     * still define serialization. The callback must not retain config references.
     * @throws Error If the supplied callback is empty.
     * @code
     * struct Point { const double x; };
     * auto point = bind<Point>()
     *     .field(Field::Float("x"), &Point::x)
     *     .construct([](const Config& config) {
     *         return Point{config.get<double>("x")};
     *     });
     * @endcode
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
     * @param validator Copyable callable accepting const Config&; return normally
     *                  to accept the values, or throw to reject them.
     * @return This binding, for chaining. Checks run in the order added.
     *
     * The callback receives normalized values after defaults and nested validation.
     * It runs when the schema is used, including from_config() and to_config().
     * Callbacks run only after this table's fields and children pass validation;
     * failures from all callbacks on that table are collected in one Error report.
     * Throw to reject a config; schema validation preserves the cause inside Error.
     * Callbacks are owned, must be copyable, and must tolerate repeated validation.
     * @throws Error If the callback is empty.
     * @code
     * binding.add_validator([](const Config& config) {
     *     if (config.get<int>("start") > config.get<int>("end"))
     *         throw Error("start must not exceed end");
     * });
     * @endcode
     */
    RecordBinding& add_validator(std::function<void(const Config&)> validator)
    {
        schema_.add_validator(std::move(validator));
        return *this;
    }

    /**
     * @brief Implements the converter read operation for this record.
     * @param view Borrowed table to normalize; its path prefixes diagnostics.
     * @return An owning T constructed from values validated by this binding.
     * @throws Error For a non-table, invalid data, or construction failure.
     *               Construction/accessor exceptions are nested with the record
     *               location; format_error() includes their original cause.
     * The view is used only during the call. Custom constructors must not retain
     * references to their temporary Config. Config::get<T>(name, binding) and
     * nested binding fields call this operation; direct Config input uses from_config().
     */
    T read(ValueView view) const
    {
        view.as_table();
        const Config validated(view.value().get<TableValue>(), schema_, std::string{view.path()});
        try
        {
            return construct_normalized(validated, std::string{view.path()});
        }
        catch (...)
        {
            // Custom constructors can report relative paths from their Config.
            std::throw_with_nested(
                detail::ValueError(detail::value_location(view.path()) + ": construction failed."));
        }
    }

    /**
     * @brief Implements the converter write operation for this record.
     * @param value Record whose declared getters provide the payload entries.
     * @return An owned table Value, normalized and validated by this binding.
     * @throws Error On validation failure. Getter/converter exceptions may propagate.
     * Equivalent in content to to_config(value); use to_value(value, binding) to
     * write through the common converter interface. No discriminator is added.
     */
    Value write(const T& value) const
    {
        return Value{to_config(value).values()};
    }

    /**
     * @brief Exports the payload schema, including defaults and validators.
     * @return A copy suitable for Config construction or Field::Table declarations.
     * Top-level fields and validators are copied; nested schema/type pointers retain
     * their shared ownership. This is not a recursive deep copy. The schema contains
     * no discriminator; a TaggedBinding adds one when it owns this payload.
     */
    Schema schema() const
    {
        return schema_;
    }

    /**
     * @brief Validates and constructs a record without changing the source config.
     * @param config Source values; may have been normalized with a different schema.
     * @return An owning T made by construct(), or T{} with named field assignments.
     * This binding's schema is applied even when config was already validated.
     * Defaults and validators run before the constructor or setters are invoked.
     * @throws Error On validation failure or when automatic construction is
     *               unavailable and no construct() callback was supplied.
     * @note User callback exceptions may propagate unchanged.
     */
    T from_config(const Config& config) const
    {
        const Config validated(config.values(), schema_);
        return construct_normalized(validated);
    }

    /**
     * @brief Serializes every declared field and validates the resulting payload.
     * @param value Source record, borrowed while its getters and converters run.
     * @return An independent Config containing the normalized payload.
     * Every field is written, including optional fields; optional() controls input
     * absence and does not suppress a getter. Custom construct() callbacks are not
     * involved in serialization. Cross-field validators also apply to this output.
     * @throws Error On invalid output. Getter/converter exceptions may propagate.
     */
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
    T construct_normalized(const Config& validated, const std::string& path = "") const
    {
        if (constructor_)
            return constructor_(validated);
        return construct_normalized(TableView(validated.values(), path));
    }

    // Automatic member assignment borrows each normalized subtree. Custom factories
    // continue through the owning Config overload above.
    T construct_normalized(const TableView& validated) const
    {
        if constexpr (std::default_initializable<T>)
        {
            for (const auto& access : accessors_)
                if (!access.set)
                    throw Error(
                        "A record binding with fields that cannot be assigned automatically "
                        "needs a construct callback");
            T value{};
            for (const auto& access : accessors_) access.set(value, validated, *this);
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
        for (const auto& access : accessors_)
            payload.emplace(access.name, access.get(value, *this));
        return payload;
    }

    /** @internal @brief Stores the getter and optional assignment operation for one field. */
    struct Access
    {
        std::string name;
        std::function<Value(const T&, const RecordBinding&)> get;
        std::function<void(T&, const TableView&, const RecordBinding&)> set;
    };

    // This adapter is used only by automatic member conversion inside a binding.
    // The usual container converters still perform all shape checks and traversal.
    struct RecursiveConversion
    {
        const RecordBinding& binding;
        bool same_schema;

        T read(ValueView view) const
        {
            if (!same_schema || binding.constructor_)
                return binding.read(view);
            const auto table = view.as_table();
            try
            {
                return binding.construct_normalized(table);
            }
            catch (...)
            {
                std::throw_with_nested(detail::ValueError(detail::value_location(view.path()) +
                                                          ": construction failed."));
            }
        }

        Value write(const T& value) const
        {
            return same_schema ? Value{binding.serialize_fields(value)} : binding.write(value);
        }
    };

    template <typename Member>
    bool references_this_schema(const Type& type) const
    {
        if constexpr (std::same_as<Member, T>)
        {
            return type.holds<RefType>() &&
                   &detail::resolve_reference(type.get<RefType>(), &schema_,
                                              detail::definition_scope(schema_, nullptr),
                                              "") == &schema_;
        }
        else if constexpr (requires { typename detail::BindingSequence<Member>::element_type; })
        {
            return type.holds<ArrayType>() &&
                   references_this_schema<typename detail::BindingSequence<Member>::element_type>(
                       *type.get<ArrayType>().element_type);
        }
        else
            return false;
    }

    template <typename Member>
    RecursiveConversion recursive_conversion(const std::string& name) const
    {
        const auto field = std::find_if(schema_.fields.begin(), schema_.fields.end(),
                                        [&](const Field& field) { return field.m_name == name; });
        return {*this,
                field != schema_.fields.end() && references_this_schema<Member>(field->m_type)};
    }

    // Tagged schemas inject a discriminator into the payload and its self children.
    // Restore the payload representation before any custom constructor/converter
    // sees it, preserving discriminator-like user fields in unrelated schemas.
    void remove_discriminator(TableValue& values, const std::string& discriminator) const
    {
        values.erase(discriminator);
        for (auto& entry : values)
        {
            const auto& name = entry.first;
            auto& value = entry.second;
            const auto field =
                std::find_if(schema_.fields.begin(), schema_.fields.end(),
                             [&](const Field& field) { return field.m_name == name; });
            const Type* type = field != schema_.fields.end() ? &field->m_type
                               : schema_.extra_entry_field   ? &schema_.extra_entry_field->m_type
                               : schema_.extra_entry_type    ? &*schema_.extra_entry_type
                                                             : nullptr;
            if (type)
                remove_discriminator(value, *type, discriminator);
        }
    }

    void remove_discriminator(Value& value, const Type& type,
                              const std::string& discriminator) const
    {
        if (type.holds<ArrayType>())
        {
            for (auto& element : value.get<ArrayValue>())
                remove_discriminator(element, *type.get<ArrayType>().element_type, discriminator);
        }
        else if (references_this_schema<T>(type))
            remove_discriminator(value.get<TableValue>(), discriminator);
    }
    /** @internal @brief Checks a candidate declaration before changing the binding. */
    RecordBinding& add_field(detail::BindingField declaration, Access access)
    {
        access.name = declaration.name();
        for (const auto& existing : accessors_)
            if (existing.name == access.name)
                throw Error("Duplicate binding field '" + access.name + "'");
        if (auto* field = std::get_if<Field>(&declaration.source))
        {
            auto candidate = schema_;
            candidate.fields.push_back(std::move(*field));
            candidate.validate();
            accessors_.push_back(std::move(access));
            schema_ = std::move(candidate);
        }
        else
        {
            if (std::none_of(schema_.fields.begin(), schema_.fields.end(),
                             [&](const Field& field) { return field.m_name == access.name; }))
                throw Error("Unknown binding field '" + access.name + "'");
            accessors_.push_back(std::move(access));
        }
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
 * @tparam T Record type. Automatic loading requires T{} and writable fields;
 *           use construct() for other construction policies.
 * @return An empty binding by value. Store the result of the fluent expression
 *         with auto; callbacks and declarations belong to that binding.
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
 * @brief Binds fields of an existing schema by name, keeping its definitions and constraints.
 * @code
 * auto mapping = bind<Node>(node_schema)
 *     .field("value", &Node::value)
 *     .field("children", &Node::children);
 * @endcode
 * Unmapped fields are still validated; serialization supplies only mapped getters,
 * so unmapped required fields need schema defaults. No schema is inferred from T.
 */
template <typename T>
RecordBinding<T> bind(Schema schema)
{
    return RecordBinding<T>{std::move(schema)};
}

/**
 * @brief Explicit tagged union of payload bindings for a polymorphic base.
 *
 * The binding owns the discriminator; concrete bindings remain payload-only.
 * Base must have a virtual destructor and kind() returning a string-like tag.
 * Serialization checks the concrete type with dynamic_cast, requiring RTTI.
 * read()/write() implement the converter contract for std::unique_ptr<Base>.
 * @tparam Base Polymorphic base with a virtual destructor and kind() for writing.
 */
template <typename Base>
    requires std::has_virtual_destructor_v<Base>
class TaggedBinding
{
   public:
    /**
     * @brief Creates a tagged binding with no cases yet.
     * @param discriminator Name of the string key used to select a concrete payload.
     * @throws Error If discriminator is empty.
     * Add at least one case before requesting a schema or performing conversions.
     * Normally constructed through tagged<Base>("kind").
     */
    explicit TaggedBinding(std::string discriminator) : discriminator_(std::move(discriminator))
    {
        if (discriminator_.empty())
            throw Error("A tagged table discriminator cannot be empty");
        schema_.tagged = TaggedTableType{discriminator_, {}};
    }

    /**
     * @brief Adds an owned payload binding for a derived type and its tag.
     * @tparam T Publicly derived concrete type, inferred from binding.
     * @param tag Nonempty, unique discriminator value; must match T::kind() when
     *            an instance of T is serialized under this case.
     * @param binding Payload-only record binding, copied/moved into this binding.
     *                It must not declare the discriminator key itself.
     * @return This tagged binding, for adding more cases or validators.
     * Reading uses the tag in the config. Writing uses value.kind() and verifies
     * that the value can be dynamic_cast to the corresponding concrete type.
     * Later changes to the supplied record binding's top-level declarations do not
     * add fields here; nested schema pointers retain their shared ownership.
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
            Case{[binding, discriminator = discriminator_](
                     Config config, const std::string& path) -> std::unique_ptr<Base>
                 {
                     auto payload = std::move(config).values();
                     binding.remove_discriminator(payload, discriminator);
                     return std::make_unique<T>(
                         binding.construct_normalized(Config(std::move(payload)), path));
                 },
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
     * @param validator Copyable callable accepting const Config& with both payload
     *                  fields and the discriminator. Throw to reject the table.
     * @return This binding, for chaining; callbacks run in the order added.
     *
     * Runs after the selected case's schema validators during loading, saving,
     * and direct use of schema(). Callbacks run only if the selected payload
     * passed validation. Failures from all
     * callbacks on this tagged binding are collected in one Error report.
     * Callbacks are owned, must be copyable, and must be safe to run repeatedly.
     * Throw to reject a config through the Error mechanism.
     * @throws Error If the callback is empty.
     */
    TaggedBinding& add_validator(std::function<void(const Config&)> validator)
    {
        schema_.add_validator(std::move(validator));
        return *this;
    }

    /**
     * @brief Exports a Schema::Tagged describing the discriminator and all cases.
     * @return A schema with copied case records and validators. Immediate case fields
     *         can be edited independently; deeper nested schema/type pointers are shared.
     * @throws Error If no cases have been added.
     * Use in Config construction or a containing Field::Table when only the schema
     * is needed. This operation does not construct an application object.
     */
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
     * @param config Source table containing the string discriminator and payload.
     * @return A non-null unique_ptr<Base> owning the selected derived object.
     *
     * Validates the selected schema once, then removes the discriminator before
     * constructing the payload. The source config is unchanged.
     * @throws Error For missing/invalid/unknown tags or invalid payloads.
     * @note Also rejects an empty binding. Case constructors and setters can propagate
     *       their own exceptions; they receive the payload without the discriminator.
     */
    std::unique_ptr<Base> from_config(const Config& config) const
    {
        require_cases();
        return construct_normalized(Config(config.values(), schema_));
    }

    /**
     * @brief Implements converter reading for an owned polymorphic value.
     * @param view Borrowed table with discriminator and payload; path is used in errors.
     * @return A unique_ptr<Base> owning the selected concrete object.
     * @throws Error For a non-table, missing/unknown tag, invalid payload, or no cases.
     * Case construction exceptions are nested with the input location. Used by
     * config.get<std::unique_ptr<Base>>(name, binding); the view is not retained.
     */
    std::unique_ptr<Base> read(ValueView view) const
    {
        require_cases();
        view.as_table();
        Config validated(view.value().get<TableValue>(), schema_, std::string{view.path()});
        try
        {
            return construct_normalized(std::move(validated), std::string{view.path()});
        }
        catch (...)
        {
            // Custom constructors can report relative paths from their payload Config.
            std::throw_with_nested(
                detail::ValueError(detail::value_location(view.path()) + ": construction failed."));
        }
    }

    /**
     * @brief Implements converter writing for a polymorphic owning pointer.
     * @param value Non-null pointer, borrowed without transferring ownership.
     * @return A validated, owning table Value with its discriminator inserted.
     * @throws Error For null, an unknown kind(), a case/type mismatch, or invalid output.
     * Calls to_config(*value); getters and converters can propagate their own exceptions.
     */
    Value write(const std::unique_ptr<Base>& value) const
    {
        if (!value)
            throw Error("Cannot serialize a null tagged value");
        return Value{to_config(*value).values()};
    }

    /**
     * @brief Selects by kind(), serializes the payload, and adds the discriminator.
     * @param value Concrete object viewed through Base; kind() must name a registered case.
     * @return An independent Config containing the discriminator and validated payload.
     * The selected payload's validators run before the tagged binding's validators.
     * This overload accepts a reference; write() accepts std::unique_ptr<Base>.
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
    /** @internal @brief Dispatches an owned normalized table to its payload binding without
     * copying.
     */
    std::unique_ptr<Base> construct_normalized(Config validated, const std::string& path = "") const
    {
        const auto tag = validated.get<std::string>(discriminator_);
        const auto& entry = find_case(tag);
        return entry.construct(std::move(validated), path);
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
        std::function<std::unique_ptr<Base>(Config, const std::string&)> construct;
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

/**
 * @brief Starts a local polymorphic binding selected by a string config entry.
 * @tparam Base Base class with a virtual destructor and string-like kind() result.
 * @param discriminator Config key owned by this binding, commonly "kind" or "type".
 * @return An empty TaggedBinding<Base>; add at least one payload with add_case().
 * @throws Error If discriminator is empty.
 * @code
 * auto frames = tagged<MoleculeFrame>("kind")
 *     .add_case("three_atom", three_atom_binding())
 *     .add_case("water_frame", water_frame_binding());
 * auto frame = frames.from_config(config); // std::unique_ptr<MoleculeFrame>
 * auto saved = frames.to_config(*frame);   // Includes "kind".
 * @endcode
 */
template <typename Base>
TaggedBinding<Base> tagged(std::string discriminator)
{
    return TaggedBinding<Base>(std::move(discriminator));
}
}  // namespace tiny_schema
