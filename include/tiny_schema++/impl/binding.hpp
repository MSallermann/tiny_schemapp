// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Explicit record and tagged bindings that pair schemas with object conversion.
 */
#include "default_value_converters.hpp"
#include "tagged_storage.hpp"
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

struct DefaultConversion
{
};
struct DefaultReader
{
};
struct AssignThroughGetter
{
};
struct NoSetter
{
};
}  // namespace detail

/**
 * @brief Describes access, conversion, and loading for one value in a record binding.
 *
 * Create a mapping with member(), property(), or element(), store it with auto,
 * and pass it to RecordBinding<T>::field(declaration, mapping). The declaration
 * supplies the config key, serialized shape, constraints, and defaults; the mapping
 * supplies access to the C++ value and its conversion policies. It does not declare
 * a field schema or implement the read()/write() converter interface itself.
 * Creating, modifying, or attaching a mapping does not invoke its callbacks.
 *
 * @tparam Getter Copyable data-member pointer or callable invoked on const T& when
 *                writing. Its result, with references and cv-qualifiers removed,
 *                defines the mapped value type M.
 * @tparam Setter Copyable callable invoked with T& and a loaded M, or a factory's
 *                internal policy for direct assignment or read-only access.
 *                A callable setter may be mutable; its return value is ignored.
 * @tparam Conversion Owned local converter, or the default-conversion policy.
 *                    Explicit converter operations must be callable on const objects.
 * @tparam Reader Owned callable accepting TableView and returning exactly M, or
 *                the default policy that reads the field's own named value.
 *                A custom reader may be mutable.
 *
 * @par Choosing access
 * member(&T::value) accesses a data member, including one inherited from a base.
 * property(getter, setter) uses member functions or callables. property(getter)
 * provides read-only access. element(&T::values, index) accesses a checked index
 * without resizing the container. Automatic loading needs T{} or an initialize()
 * factory, and an assignable destination for every mapped field. Read-only
 * properties and const members need RecordBinding::construct() to supply the record instead.
 *
 * @par Loading and writing
 * Ordinary loading converts the field's named ValueView and assigns the result.
 * An absent optional field keeps its C++ initial value; a schema default counts
 * as present. Default conversion uses converter<M>, with the enclosing binding
 * as a fallback for supported recursive members. convert_with() selects an
 * explicit converter, including a child binding or an application container
 * converter. Supported container converters can compose an element policy.
 *
 * load_from() replaces reading with a callback over the surrounding normalized
 * TableView, retaining the selected writing policy. It runs even if this field's
 * optional key is absent. Input validation, defaults, and schema validators all
 * precede automatic assignment; a reader cannot rescue missing required fields
 * or malformed input. It owns the invariants of the C++ value it returns.
 *
 * Saving invokes every mapped getter, including for optional fields, converts
 * each result to Value, and validates the output through the binding's schema.
 * It never calls a load_from() reader or an initialize() factory. An initialize()
 * factory supplies the starting object before all mapped assignments and readers.
 * RecordBinding::construct() replaces all automatic assignments and readers,
 * while keeping the getters and writers.
 * Validation and defaults still precede the constructor callback. Registering
 * construct() before or after a mapping does not change this behavior.
 *
 * @par Ownership and modifiers
 * Mappings own their accessors and policies by value. Policies used in a binding
 * must be copyable, and captured references must outlive every mapping or binding
 * that uses them. Input views are borrowed and must not escape a reader callback.
 *
 * convert_with() and load_from() are non-mutating: each returns a new mapping,
 * potentially with a different C++ type. Store or chain the returned value;
 * discarding it leaves the original unchanged. The modifiers work in either
 * order. Reapplying one replaces only that policy, preserving access and the
 * other policy. A stored mapping may be reused in independent field declarations.
 *
 * @code
 * struct Count { int value = 0; };
 * struct Settings { Count count; };
 * const auto count_conversion = make_converter<Count>(
 *     [](ValueView input) { return Count{input.as<int>()}; },
 *     [](const Count& count) { return to_value(count.value); });
 *
 * const auto stored = member(&Settings::count).convert_with(count_conversion);
 * const auto aliased = stored.load_from([count_conversion](TableView input) {
 *     const auto key = input.contains("count") ? "count" : "legacy_count";
 *     return input[key].as<Count>(count_conversion);
 * });
 * // 'stored' still uses ordinary named-field loading; 'aliased' uses the callback.
 * const auto binding = bind<Settings>()
 *     .field(Field::Int("legacy_count").optional())
 *     .field(Field::Int("count").optional(), aliased);
 * const Config input(make_table({{"legacy_count", 3}}), binding.schema());
 * const auto settings = binding.from_config(input); // settings.count.value == 3
 * const auto saved = binding.to_config(settings);  // Writes count = 3.
 * // legacy_count is an unmapped input, so it is absent from saved.
 * @endcode
 * @see member, property, element, RecordBinding::field, make_converter
 */
template <typename Getter, typename Setter, typename Conversion = detail::DefaultConversion,
          typename Reader = detail::DefaultReader>
class FieldMapping
{
   public:
    /** @internal @brief Prefer the member(), property(), and element() factories. */
    FieldMapping(Getter getter, Setter setter = {}, Conversion conversion = {}, Reader reader = {})
        : getter_(std::move(getter)),
          setter_(std::move(setter)),
          conversion_(std::move(conversion)),
          reader_(std::move(reader))
    {
    }

    /**
     * @brief Returns a mapping using an owned local conversion policy.
     * @tparam Policy Copyable converter type, inferred from conversion.
     * @param conversion Converter for the complete mapped value M, or an element
     *                   policy composed by a supported container converter. A
     *                   record binding, tagged binding, or make_converter() result
     *                   can be used wherever its converted type matches.
     * @return A new mapping with this policy, preserving the getter, setter, and
     *         any load_from() reader. The original mapping is unchanged.
     *
     * Automatic named-field loading needs read(ValueView) -> M, and saving needs
     * write(const M&) -> Value, both callable through const references. Either may
     * accept a trailing const ReadContext& or const WriteContext&, respectively. Container
     * composition may supply these operations for M from an element converter.
     * A converter for the complete M takes precedence over element composition.
     *
     * With load_from(), only this policy's writer is used; the custom reader
     * completely replaces its read operation. Read-only mappings used with
     * construct() likewise need only writing. Schema declarations remain explicit:
     * selecting a converter does not infer a field type or its constraints.
     *
     * Calling this again replaces the previous conversion policy. It may precede
     * or follow load_from(); both orders select the same reading and writing policies.
     */
    template <typename Policy>
        requires std::copy_constructible<Policy>
    [[nodiscard]] auto convert_with(Policy conversion) const
    {
        return FieldMapping<Getter, Setter, Policy, Reader>{getter_, setter_, std::move(conversion),
                                                            reader_};
    }

    /**
     * @brief Returns a mapping that loads its value from the surrounding config.
     * @tparam Callback Copyable callable type, inferred from reader; may be mutable.
     * @param reader Callable accepting a borrowed TableView and optionally a trailing
     *               const ReadContext&, returning exactly the mapped type M, not a reference
     *               or merely a convertible type. Forward context explicitly to child reads.
     *               If both signatures are callable, the contextual overload is selected
     *               and must return exactly M.
     * @return A new mapping with this reader, preserving access and conversion.
     *         The original mapping is unchanged; any previous reader is replaced.
     *
     * The destination must be writable: this modifier cannot make a const member
     * or a getter-only property assignable. During automatic assignment the reader
     * runs once for this mapping, even if its own optional key is absent. Missing
     * required fields and malformed supplied values fail schema validation first.
     *
     * The view contains the complete normalized table, including sibling defaults,
     * regardless of field assignment order. It reflects input values, not the
     * contents of previously assigned C++ members. Views and references into them
     * must not escape the callback. Schema validators have already run.
     *
     * The reader's result goes directly to the member or setter; the conversion
     * policy's read operation is bypassed. The reader owns the returned object's
     * invariants. No implicit serialization or validation of that C++ result is
     * performed. A child binding may be used explicitly inside the callback when
     * its conversion and validation are needed.
     *
     * An initialize() factory runs before the reader and all mapped assignments.
     * Writing and schema-only validation do not invoke the reader. A construct()
     * callback bypasses it along with all other automatic assignments, regardless
     * of registration order; validation and defaults still precede construction.
     * During loading, general reader/setter failures carry the field location and
     * nested cause; checked view errors retain the path of the value that failed.
     * May be combined with convert_with() in either order to select a writer.
     */
    template <typename Callback>
        requires std::copy_constructible<Callback>
    [[nodiscard]] auto load_from(Callback reader) const
    {
        static_assert(std::invocable<Callback&, TableView> ||
                          std::invocable<Callback&, TableView, const ReadContext&>,
                      "tiny_schema: load_from() callback must accept TableView, optionally "
                      "followed by const ReadContext&");
        return FieldMapping<Getter, Setter, Conversion, Callback>{getter_, setter_, conversion_,
                                                                  std::move(reader)};
    }

   private:
    template <typename>
    friend class RecordBinding;
    Getter getter_;
    Setter setter_;
    Conversion conversion_;
    Reader reader_;
};

/**
 * @brief Maps a data member of the bound type or an accessible base class.
 * Writable members support automatic assignment; const members need construct().
 */
template <typename Member, typename Owner>
    requires std::is_member_object_pointer_v<Member Owner::*>
auto member(Member Owner::* pointer)
{
    return FieldMapping<Member Owner::*, detail::AssignThroughGetter>{pointer};
}

/**
 * @brief Maps getter/setter member functions or callables.
 * The getter accepts const T&; the setter accepts T& and the getter's value type.
 * Omitting the setter creates a read-only property requiring construct() to load.
 */
template <typename Getter, typename Setter = detail::NoSetter>
    requires std::copy_constructible<Getter> && std::copy_constructible<Setter>
auto property(Getter getter, Setter setter = {})
{
    return FieldMapping<Getter, Setter>{std::move(getter), std::move(setter)};
}

/**
 * @brief Maps one element of a data member supporting std::size() and operator[].
 * Checks bounds when reading and writing; never resizes the container. Automatic
 * loading requires an assignable lvalue element and a large enough container in
 * T{} or the object returned by initialize().
 */
template <typename Member, typename Owner>
    requires std::is_member_object_pointer_v<Member Owner::*>
auto element(Member Owner::* pointer, std::size_t index)
{
    constexpr bool indexable = requires(Member& elements, const Member& const_elements) {
        bool(index >= std::size(elements));
        bool(index >= std::size(const_elements));
        elements[index];
        const_elements[index];
    };
    static_assert(indexable,
                  "tiny_schema: element() requires a member supporting std::size(member) and "
                  "member[index] for mutable and const access");
    auto getter = [pointer, index](auto& value) -> decltype(auto)
    {
        if constexpr (indexable)
        {
            auto& elements = value.*pointer;
            if (index >= std::size(elements))
                throw Error("Binding field index is outside the member's bounds");
            return elements[index];
        }
        else
            // Keep binding deduction well-formed after the failed assertion above.
            return std::size_t{};
    };
    return FieldMapping<decltype(getter), detail::AssignThroughGetter>{std::move(getter)};
}

/**
 * @brief Explicit payload schema and bidirectional conversion for a record type.
 *
 * Create with bind<T>(), then declare named fields, or use bind<T>(schema)
 * and map existing fields by name. field(declaration) adds an unmapped declaration.
 * Without construct(), loading creates T{} or calls initialize(), then assigns
 * writable fields in mapping registration order; mapping uses names, not constructor
 * argument positions. Missing optional fields retain their initial C++ values
 * unless a load_from() reader is supplied; such readers always run.
 * Callbacks and converters are owned by value and must be copyable; captured
 * references must remain valid. No global registration occurs. read()/write()
 * also make the binding a converter for nested fields and Config::get<T>().
 * @tparam T Application record type; no inheritance or schema methods are required.
 *
 * Choose field(declaration, &T::member) for direct storage, or supply a mapping
 * made with member(), property(), or element(). Mapping modifiers convert_with()
 * and load_from() select conversion and reading policies. Each declaration's name
 * is its config key, independent of the C++ member name. Fields can also name an
 * existing schema declaration.
 * When no default converter exists, recursive members use this binding through the
 * ordinary container converters. Explicit converters take precedence.
 * Automatic recursion through vectors and fixed arrays reuses normalized child
 * values when their references resolve to this schema. Other schemas and explicit
 * converters retain their own validation. initialize() and construct() receive an
 * owning Config; recursive initialization copies normalized subtrees without revalidation.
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
     * Use field("name", mapping) to reuse declarations without duplicating them.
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
     * @brief Adds a schema declaration without a getter or assignment operation.
     * @param declaration New field, validated together with the existing schema.
     * @return This binding, for further declarations or mappings.
     *
     * Useful for auxiliary inputs consumed by load_from(), initialize(), or construct().
     * Map it later with field("name", mapping) when it should also be stored/written.
     * Unmapped fields are still validated. They produce no output, so required
     * unmapped fields need schema defaults for serialization to succeed.
     * @throws Error If the resulting schema is invalid, including duplicate names.
     *               A rejected declaration leaves the binding unchanged.
     */
    RecordBinding& field(Field declaration)
    {
        auto candidate = schema_;
        candidate.fields.push_back(std::move(declaration));
        candidate.validate();
        schema_ = std::move(candidate);
        return *this;
    }

    /**
     * @brief Shorthand for field(declaration, member(pointer)).
     * @param declaration New Field or the name of an existing schema declaration.
     * @param pointer Data member of T or an accessible base class.
     */
    template <typename Member, typename Owner>
        requires std::is_member_object_pointer_v<Member Owner::*>
    RecordBinding& field(detail::BindingField declaration, Member Owner::* pointer)
    {
        constexpr bool accessible = std::is_invocable_v<Member Owner::*, const T&>;
        static_assert(accessible,
                      "tiny_schema: field() data member must belong to the record or an accessible "
                      "base class");
        if constexpr (accessible)
            return field(std::move(declaration), member(pointer));
        else
            return *this;
    }

    /**
     * @brief Declares a field and maps its storage, conversion, and loading behavior.
     * @param declaration New Field or the name of an existing schema declaration.
     * @param mapping Owned mapping from member(), property(), or element().
     * @return This binding, for chaining.
     *
     * Default conversion uses converter<Member>, then the recursive binding fallback.
     * convert_with() selects an explicit converter. load_from() replaces reading
     * with a callback over the surrounding normalized table, retaining the writer.
     * Ordinary loading skips absent optional fields; load_from() always runs.
     * All validation precedes initialization and assignment. initialize() supplies
     * the starting object; construct() replaces initialization and all assignments.
     * Every mapped getter runs when writing, including for optional fields.
     * @throws Error For invalid declarations, including duplicate or unknown names.
     *               A rejected declaration leaves the binding unchanged.
     * @code
     * auto settings = bind<Settings>()
     *     .field(Field::Int("count"), &Settings::count)
     *     .field(Field::Table("child", child.schema()),
     *            member(&Settings::child).convert_with(child))
     *     .field(Field::Float("temperature"),
     *            property(&Settings::temperature, &Settings::set_temperature))
     *     .field(Field::Int("first"), element(&Settings::indices, 0));
     * @endcode
     */
    template <typename Getter, typename Setter, typename Conversion, typename Reader>
        requires std::invocable<const Getter&, const T&>
    RecordBinding& field(detail::BindingField declaration,
                         FieldMapping<Getter, Setter, Conversion, Reader> mapping)
    {
        using Member = std::remove_cvref_t<std::invoke_result_t<const Getter&, const T&>>;
        static_assert(!std::is_void_v<Member>,
                      "tiny_schema: a field getter must return a value or reference, not void");
        if constexpr (!std::is_void_v<Member>)
        {
            constexpr bool default_conversion = std::same_as<Conversion, detail::DefaultConversion>;
            constexpr bool custom_reader = !std::same_as<Reader, detail::DefaultReader>;
            constexpr bool assign_through_getter =
                std::same_as<Setter, detail::AssignThroughGetter>;
            constexpr bool writable = []
            {
                if constexpr (assign_through_getter && std::is_invocable_v<const Getter&, T&>)
                {
                    using Reference = std::invoke_result_t<const Getter&, T&>;
                    return std::is_lvalue_reference_v<Reference> &&
                           std::is_assignable_v<Reference, Member>;
                }
                else
                    return std::invocable<Setter&, T&, Member>;
            }();
            constexpr bool valid_setter =
                assign_through_getter || std::same_as<Setter, detail::NoSetter> || writable;
            constexpr bool contextual_reader =
                std::invocable<Reader&, const TableView&, const ReadContext&>;
            // Validate the selected overload: an ordinary reader must not hide an
            // invalid contextual result, including one that would narrow on assignment.
            constexpr bool valid_reader = []
            {
                if constexpr (!custom_reader)
                    return true;
                else if constexpr (contextual_reader)
                    return requires(Reader& reader, const TableView& view,
                                    const ReadContext& context) {
                        { std::invoke(reader, view, context) } -> std::same_as<Member>;
                    };
                else
                    return requires(Reader& reader, const TableView& view) {
                        { std::invoke(reader, view) } -> std::same_as<Member>;
                    };
            }();
            constexpr bool readable =
                custom_reader ||
                (default_conversion ? (detail::ReadableAs<Member, converter<Member>> ||
                                       detail::ReadableAs<Member, RecordBinding>)
                                    : detail::ReadableAs<Member, Conversion>);
            constexpr bool valid_conversion =
                assign_through_getter || std::same_as<Setter, detail::NoSetter> || readable;
            static_assert(valid_setter,
                          "A property setter must accept the record and the getter's value type");
            static_assert(!custom_reader || writable, "load_from() needs a writable mapping");
            static_assert(valid_reader,
                          "load_from() must accept TableView, optionally const ReadContext&, and "
                          "return the mapping's exact value type");
            static_assert(valid_conversion,
                          "A writable property needs a reader or a readable conversion policy");

            if constexpr (valid_setter && (!custom_reader || writable) && valid_reader &&
                          valid_conversion)
            {
                Access access;
                access.get = [getter = mapping.getter_, conversion = mapping.conversion_,
                              name = declaration.name()](const T& value,
                                                         const RecordBinding& binding,
                                                         const WriteContext& context)
                {
                    // Default policies disappear in some specializations; keep their
                    // captures warning-free when compiling with unused-capture checks.
                    (void)conversion;
                    if constexpr (!default_conversion)
                        return to_value(std::invoke(getter, value), conversion, context);
                    else if constexpr (detail::WritableAs<Member, converter<Member>>)
                        return to_value(std::invoke(getter, value), context);
                    else
                        return to_value(std::invoke(getter, value),
                                        binding.template recursive_conversion<Member>(name),
                                        context);
                };

                if constexpr (writable && readable)
                {
                    access.set =
                        [getter = std::move(mapping.getter_), setter = std::move(mapping.setter_),
                         conversion = std::move(mapping.conversion_),
                         reader = std::move(mapping.reader_), name = declaration.name()](
                            T& value, const TableView& config, const RecordBinding& binding,
                            const ReadContext& context) mutable
                    {
                        // Compile-time mapping choices can leave any of these captures unused;
                        // retain them without triggering warnings in consumer instantiations.
                        (void)getter;
                        (void)setter;
                        (void)conversion;
                        (void)reader;
                        auto assign = [&](Member loaded)
                        {
                            if constexpr (assign_through_getter)
                                std::invoke(getter, value) = std::move(loaded);
                            else
                                std::invoke(setter, value, std::move(loaded));
                        };
                        if constexpr (custom_reader)
                        {
                            try
                            {
                                if constexpr (contextual_reader)
                                    assign(std::invoke(reader, config, context));
                                else
                                    assign(std::invoke(reader, config));
                            }
                            catch (const detail::ValueError&)
                            {
                                throw;
                            }
                            catch (...)
                            {
                                std::throw_with_nested(detail::ValueError(
                                    detail::child_parameter_path(config.path_, name) +
                                    ": field loading failed."));
                            }
                        }
                        else if (config.contains(name))
                        {
                            if constexpr (!default_conversion)
                                assign(config[name].template as<Member>(conversion, context));
                            else if constexpr (detail::ReadableAs<Member, converter<Member>>)
                                assign(config[name].template as<Member>(context));
                            else
                                assign(config[name].template as<Member>(
                                    binding.template recursive_conversion<Member>(name), context));
                        }
                    };
                }
                return add_field(std::move(declaration), std::move(access));
            }
            return *this;
        }
        else
            return *this;
    }

    /**
     * @brief Supplies the starting object before automatic field assignment.
     * @param initializer Copyable callable receiving const Config& and returning T.
     *                    Replaces any previously installed initializer.
     * @return This binding, for chaining.
     *
     * Defaults, schema validation, and validators run before the callback. Its
     * returned object then receives every mapped assignment, including load_from()
     * readers, in mapping registration order. Ordinary absent optional fields keep
     * their initialized values; schema defaults count as present and are assigned.
     * Registering initialize() before or after fields has the same effect.
     *
     * Use for non-default-constructible records with writable members, constructor
     * dependencies, or storage that must be sized before element() assignments.
     * T must be movable or copyable, and every mapped field must be assignable.
     * Read-only mappings still need construct(). The initializer is owned by value;
     * captured references must remain valid, and it must not retain config references.
     * Writing and schema-only validation do not invoke it.
     *
     * initialize() and construct() are mutually exclusive. Rejected registration
     * leaves the existing factory unchanged.
     * @throws Error If the callback is empty or construct() is already installed.
     * @code
     * struct Settings {
     *     explicit Settings(int seed) : seed(seed) {}
     *     int seed;
     *     int count = 0;
     * };
     * auto settings = bind<Settings>()
     *     .field(Field::Int("seed"), &Settings::seed)
     *     .field(Field::Int("count"), &Settings::count)
     *     .initialize([](const Config& config) {
     *         return Settings{config.get<int>("seed")};
     *     });
     * @endcode
     */
    RecordBinding& initialize(std::function<T(const Config&)> initializer)
    {
        return initialize<std::function<T(const Config&)>>(std::move(initializer));
    }

    /**
     * @brief Installs an initializer with optional per-call application context.
     * @tparam Factory Copyable callable, invoked as mutable when needed.
     * @param factory Accepts const Config&, optionally followed by const ReadContext&,
     *                and returns T. Context is borrowed only during construction.
     * @return This binding, with the same validation and assignment rules as the
     *         ordinary initializer overload. The contextual signature takes precedence.
     * @throws Error For an empty callback or conflicting construction policy.
     */
    template <typename Factory>
    RecordBinding& initialize(Factory factory)
    {
        constexpr bool copyable = std::is_copy_constructible_v<Factory>;
        constexpr bool contextual =
            std::is_invocable_r_v<T, Factory&, const Config&, const ReadContext&>;
        constexpr bool ordinary = std::is_invocable_r_v<T, Factory&, const Config&>;
        static_assert(copyable, "tiny_schema: initialize() callback must be copy constructible");
        static_assert(contextual || ordinary,
                      "tiny_schema: initialize() callback must accept const Config&, optionally "
                      "followed by const ReadContext&, and return the bound type");
        if constexpr (copyable && (contextual || ordinary))
        {
            // Stateless lambdas also convert to bool via a function pointer, which is always
            // non-null. Only test actual nullable callbacks to avoid spurious -Waddress warnings.
            if constexpr (std::is_pointer_v<Factory> || requires { factory.operator bool(); })
                if (!static_cast<bool>(factory))
                    throw Error("A binding initializer cannot be empty");
            if (constructor_)
                throw Error("A record binding cannot combine initialize() and construct()");
            // Copy-only callbacks satisfy the contract even when they explicitly delete moving.
            initializer_ = [factory = std::move_if_noexcept(factory)](
                               const Config& config, const ReadContext& context) mutable -> T
            {
                if constexpr (contextual)
                    return std::invoke(factory, config, context);
                else
                    return std::invoke(factory, config);
            };
        }
        return *this;
    }

    /**
     * @brief Replaces automatic field assignment with a custom constructor callback.
     * @param constructor Copyable callable receiving const Config& and returning T.
     *                    Replaces any previously installed constructor.
     * @return This binding, for chaining.
     *
     * The callback receives a Config validated against this binding's schema and
     * returns T. Use for immutable records or a factory that handles every field.
     * Use initialize() for a factory followed by mapped assignments. construct()
     * bypasses every field setter and load_from() reader, regardless of registration order.
     * Input validation and defaults still run first. Getters and conversion policies
     * still define serialization. The callback must not retain config references.
     * construct() and initialize() are mutually exclusive. Rejected registration
     * leaves the existing factory unchanged.
     * @throws Error If the callback is empty or initialize() is already installed.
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
        return construct<std::function<T(const Config&)>>(std::move(constructor));
    }

    /**
     * @brief Installs a constructor with optional per-call application context.
     * @tparam Factory Copyable callable, invoked as mutable when needed.
     * @param factory Accepts const Config&, optionally followed by const ReadContext&,
     *                and returns T. Context is borrowed only during construction.
     * @return This binding, with the same validation and assignment rules as the
     *         ordinary constructor overload. The contextual signature takes precedence.
     * @throws Error For an empty callback or conflicting construction policy.
     */
    template <typename Factory>
    RecordBinding& construct(Factory factory)
    {
        constexpr bool copyable = std::is_copy_constructible_v<Factory>;
        constexpr bool contextual =
            std::is_invocable_r_v<T, Factory&, const Config&, const ReadContext&>;
        constexpr bool ordinary = std::is_invocable_r_v<T, Factory&, const Config&>;
        static_assert(copyable, "tiny_schema: construct() callback must be copy constructible");
        static_assert(contextual || ordinary,
                      "tiny_schema: construct() callback must accept const Config&, optionally "
                      "followed by const ReadContext&, and return the bound type");
        if constexpr (copyable && (contextual || ordinary))
        {
            // Test function pointers and explicit bool operators, not a stateless lambda's
            // always-non-null conversion to a function pointer.
            if constexpr (std::is_pointer_v<Factory> || requires { factory.operator bool(); })
                if (!static_cast<bool>(factory))
                    throw Error("A binding constructor cannot be empty");
            if (initializer_)
                throw Error("A record binding cannot combine initialize() and construct()");
            // Capture with the same copyability requirement checked above, not a hidden move.
            constructor_ = [factory = std::move_if_noexcept(factory)](
                               const Config& config, const ReadContext& context) mutable -> T
            {
                if constexpr (contextual)
                    return std::invoke(factory, config, context);
                else
                    return std::invoke(factory, config);
            };
        }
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
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owning T constructed from values validated by this binding.
     * @throws Error For a non-table, invalid data, or construction failure.
     *               Construction/accessor exceptions are nested with the record
     *               location; format_error() includes their original cause.
     * The view is used only during the call. Custom factories must not retain
     * references to their temporary Config. Config::get<T>(name, binding) and
     * nested binding fields call this operation; direct Config input uses from_config().
     */
    T read(ValueView view, const ReadContext& context = {}) const
    {
        view.as_table();
        const Config validated(view.value().get<TableValue>(), schema_, std::string{view.path()});
        try
        {
            return construct_normalized(validated, context, std::string{view.path()});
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
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owned table Value, normalized and validated by this binding.
     * @throws Error On validation failure. Getter/converter exceptions may propagate.
     * Equivalent in content to to_config(value); use to_value(value, binding) to
     * write through the common converter interface. No discriminator is added.
     */
    Value write(const T& value, const WriteContext& context = {}) const
    {
        return Value{to_config(value, context).values()};
    }

    /**
     * @brief Exports the payload schema, including defaults and validators.
     * @return A copy suitable for Config construction or Field::Table declarations.
     * Top-level fields and validators are copied; nested schema/type pointers retain
     * their shared ownership. This is not a recursive deep copy. The schema contains
     * no discriminator; a TaggedBinding adds one when it owns this payload.
     * Use schema().deep_copy() before independently editing nested declarations.
     */
    Schema schema() const
    {
        return schema_;
    }

    /**
     * @brief Validates and constructs a record without changing the source config.
     * @param config Source values; may have been normalized with a different schema.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owning T made by construct(), or by initialize()/T{} followed by
     *         named field assignments.
     * This binding's schema is applied even when config was already validated.
     * Defaults and validators run before factories or setters are invoked.
     * @throws Error On validation failure, or if loading requires a missing
     *               initialize()/construct() callback or an unassignable mapping.
     * @note User callback exceptions may propagate unchanged.
     */
    T from_config(const Config& config, const ReadContext& context = {}) const
    {
        const Config validated(config.values(), schema_);
        return construct_normalized(validated, context);
    }

    /**
     * @brief Serializes every declared field and validates the resulting payload.
     * @param value Source record, borrowed while its getters and converters run.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An independent Config containing the normalized payload.
     * Every field is written, including optional fields; optional() controls input
     * absence and does not suppress a getter. initialize()/construct() callbacks are not
     * involved in serialization. Cross-field validators also apply to this output.
     * @throws Error On invalid output. Getter/converter exceptions may propagate.
     */
    Config to_config(const T& value, const WriteContext& context = {}) const
    {
        return Config(serialize_fields(value, context), schema_);
    }

   private:
    /**
     * @internal
     * @brief Constructs from this binding's already-normalized payload.
     * TaggedBinding uses this after validating the selected schema, so callbacks
     * and defaults are applied only once per tagged conversion.
     */
    T construct_normalized(const Config& validated, const ReadContext& context,
                           const std::string& path = "") const
    {
        if (constructor_)
            return constructor_(validated, context);
        if (initializer_)
            return construct_and_assign(
                TableView(validated.values(), path),
                [&] { return initializer_(validated, context); }, context);
        return construct_normalized(TableView(validated.values(), path), context);
    }

    // Automatic member assignment borrows each normalized subtree. Custom factories
    // continue through the owning Config overload above.
    T construct_normalized(const TableView& validated, const ReadContext& context) const
    {
        return construct_and_assign(
            validated,
            []() -> T
            {
                if constexpr (std::default_initializable<T>)
                    return T{};
                else
                    throw Error(
                        "A record binding without a default constructor needs an "
                        "initialize() or construct() callback");
            },
            context);
    }

    // Both initialization policies use the same assignment pipeline. Check the
    // mappings before invoking a factory that may have application side effects.
    template <typename Factory>
    T construct_and_assign(const TableView& validated, Factory factory,
                           const ReadContext& context) const
    {
        // Assignment-based loading can return a copy-only record as well as a movable one.
        if constexpr (std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>)
        {
            for (const auto& access : accessors_)
                if (!access.set)
                    throw Error(
                        "A record binding with fields that cannot be assigned automatically "
                        "needs a construct callback");
            T value = factory();
            for (const auto& access : accessors_) access.set(value, validated, *this, context);
            if constexpr (std::is_move_constructible_v<T>)
                return value;
            else
                // Force the copy path: an explicitly deleted move can otherwise win overload
                // resolution.
                return std::as_const(value);
        }
        else
        {
            throw Error(
                "Automatic member assignment needs a movable or copyable record; "
                "use a construct() callback instead");
        }
    }

    /** @internal @brief Collects getter output; the owning binding validates it once. */
    TableValue serialize_fields(const T& value, const WriteContext& context) const
    {
        TableValue payload;
        payload.reserve(accessors_.size());
        for (const auto& access : accessors_)
            payload.emplace(access.name, access.get(value, *this, context));
        return payload;
    }

    /** @internal @brief Stores the getter and optional assignment operation for one field. */
    struct Access
    {
        std::string name;
        std::function<Value(const T&, const RecordBinding&, const WriteContext&)> get;
        std::function<void(T&, const TableView&, const RecordBinding&, const ReadContext&)> set;
    };

    // This adapter is used only by automatic member conversion inside a binding.
    // The usual container converters still perform all shape checks and traversal.
    struct RecursiveConversion
    {
        const RecordBinding& binding;
        bool same_schema;

        T read(ValueView view, const ReadContext& context = {}) const
        {
            if (!same_schema || binding.constructor_)
                return binding.read(view, context);
            const auto table = view.as_table();
            try
            {
                if (binding.initializer_)
                    return binding.construct_normalized(view.as<Config>(), context,
                                                        std::string{view.path()});
                return binding.construct_normalized(table, context);
            }
            catch (...)
            {
                std::throw_with_nested(detail::ValueError(detail::value_location(view.path()) +
                                                          ": construction failed."));
            }
        }

        Value write(const T& value, const WriteContext& context = {}) const
        {
            return same_schema ? Value{binding.serialize_fields(value, context)}
                               : binding.write(value, context);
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
        // Name the predicate argument separately from the result to keep -Wshadow builds clean.
        const auto field =
            std::find_if(schema_.fields.begin(), schema_.fields.end(),
                         [&](const Field& existing) { return existing.m_name == name; });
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
            // Keep the predicate's candidate distinct from the resulting field iterator for
            // -Wshadow.
            const auto field =
                std::find_if(schema_.fields.begin(), schema_.fields.end(),
                             [&](const Field& existing) { return existing.m_name == name; });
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
        // Optional arrays and self tables retain explicit nulls after validation.
        if (value.holds<Null>())
            return;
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
            // Avoid shadowing the if-initializer's field pointer, which is also in scope in this
            // else.
            if (std::none_of(schema_.fields.begin(), schema_.fields.end(),
                             [&](const Field& existing) { return existing.m_name == access.name; }))
                throw Error("Unknown binding field '" + access.name + "'");
            accessors_.push_back(std::move(access));
        }
        return *this;
    }

    template <typename ValueType, typename Storage>
    friend class TaggedBinding;

    Schema schema_;
    std::vector<Access> accessors_;
    std::function<T(const Config&, const ReadContext&)> initializer_;
    std::function<T(const Config&, const ReadContext&)> constructor_;
};

/**
 * @brief Starts a local record binding; T needs no tiny_schema methods.
 * @tparam T Record type. Automatic loading requires T{} or initialize(), a movable
 *           or copyable record, and writable fields. Use construct() to supply the
 *           complete record without assignment.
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
 * @brief Tagged payload bindings with customizable result storage.
 *
 * The binding owns the discriminator; concrete bindings remain payload-only.
 * Storage wraps constructed payloads and provides checked access when writing.
 * Payload types need no shared base or kind() method. Saving requires exactly one
 * matching case; no match or multiple matches are errors, never order-dependent.
 * read()/write() implement the converter contract for ValueType, including move-only values.
 * @tparam ValueType Complete application value returned by loading.
 * @tparam Storage Copyable adapter with const wrap<T>(T) -> ValueType and
 *                 get_if<T>(const ValueType&) -> const T* operations.
 * @see tagged_storage
 */
template <typename ValueType, typename Storage = tagged_storage<ValueType>>
class TaggedBinding
{
    static_assert(std::is_same_v<ValueType, std::remove_cvref_t<ValueType>> &&
                      std::is_object_v<ValueType>,
                  "tiny_schema: a tagged value must be an unqualified object type");
    // An explicitly deleted move must not disqualify an otherwise copyable tagged value.
    static_assert(std::is_move_constructible_v<ValueType> ||
                      std::is_copy_constructible_v<ValueType>,
                  "tiny_schema: a tagged value must be movable or copyable");
    static_assert(std::is_copy_constructible_v<Storage>,
                  "tiny_schema: tagged storage adapters must be copy constructible");

   public:
    using value_type = ValueType;

    /**
     * @brief Creates a tagged binding with no cases yet.
     * @param discriminator Nonempty string key selecting a payload in the input.
     * @param storage Adapter owned by this binding; copied when the binding is copied.
     * @throws Error If discriminator is empty.
     * Add cases before requesting a schema or performing conversions.
     */
    explicit TaggedBinding(std::string discriminator, Storage storage = {})
        // Storage is required to be copyable, so retain that fallback when its move is deleted.
        : discriminator_(std::move(discriminator)), storage_(std::move_if_noexcept(storage))
    {
        if (discriminator_.empty())
            throw Error("A tagged table discriminator cannot be empty");
        schema_.tagged = TaggedTableType{discriminator_, {}};
    }

    /**
     * @brief Adds a concrete payload binding and its serialized tag.
     * @tparam T Concrete type supported by the adapter, inferred from binding.
     * @param tag Nonempty, unique discriminator value owned by this binding.
     * @param binding Owned payload-only record binding; must not declare the discriminator.
     * @return This binding, for adding more cases or validators.
     *
     * Reading selects by tag, constructs T, and calls storage.wrap<T>(). Writing
     * selects the unique case whose storage.get_if<T>() returns non-null. Registering
     * the same stored type under several tags generally makes writing ambiguous;
     * use distinct payload types when those alternatives must round-trip.
     * Later top-level changes to the supplied binding do not affect this case;
     * nested schema pointers retain their shared ownership.
     * @throws Error For duplicate/empty tags or invalid case schemas. Rejection
     *               leaves the existing binding unchanged.
     */
    template <typename T>
    TaggedBinding& add_case(std::string tag, RecordBinding<T> binding)
    {
        constexpr bool concrete = !std::is_abstract_v<T>;
        // Copy-only cases are valid; model the actual prvalue passed from the binding to wrap().
        // An artificial T&& argument would instead select an explicitly deleted move constructor.
        constexpr bool constructible =
            std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>;
        constexpr bool can_wrap = requires(const Storage& storage, const Config& config) {
            { storage.template wrap<T>(binding.from_config(config)) } -> std::same_as<ValueType>;
        };
        constexpr bool can_access = requires(const Storage& storage, const ValueType& value) {
            { storage.template get_if<T>(value) } -> std::same_as<const T*>;
        };
        static_assert(concrete,
                      "tiny_schema: add_case<T>() requires a concrete, non-abstract case type");
        static_assert(constructible,
                      "tiny_schema: add_case<T>() must be able to move or copy the constructed "
                      "case into owned storage");
        static_assert(can_wrap,
                      "tiny_schema: tagged storage must provide wrap<T>(T) const returning "
                      "the tagged value type; check whether the storage supports this case type");
        static_assert(can_access,
                      "tiny_schema: tagged storage must provide get_if<T>(const ValueType&) const "
                      "returning const T* (null when the case does not match)");
        if constexpr (concrete && constructible && can_wrap && can_access)
        {
            auto candidate = schema_;
            candidate.add_case(tag, binding.schema());
            candidate.validate();
            cases_.emplace(std::move(tag),
                           Case{[binding, discriminator = discriminator_](
                                    const Storage& storage, Config config, const std::string& path,
                                    const ReadContext& context) -> ValueType
                                {
                                    auto payload = std::move(config).values();
                                    binding.remove_discriminator(payload, discriminator);
                                    return storage.template wrap<T>(binding.construct_normalized(
                                        Config(std::move(payload)), context, path));
                                },
                                [](const Storage& storage, const ValueType& value) -> const void*
                                { return storage.template get_if<T>(value); },
                                [binding](const void* payload, const WriteContext& context)
                                {
                                    return binding.serialize_fields(*static_cast<const T*>(payload),
                                                                    context);
                                }});
            schema_ = std::move(candidate);
        }
        return *this;
    }

    /**
     * @brief Adds a check of the selected normalized payload, including its tag.
     * @param validator Owned, copyable callback accepting const Config&; throw to reject.
     * @return This binding, for chaining.
     * Runs after the selected case's validators during loading, saving, and direct
     * schema use, only if the payload passed validation. Callback failures are
     * collected in one Error report. Callbacks must be safe to run repeatedly.
     * @throws Error If the callback is empty.
     */
    TaggedBinding& add_validator(std::function<void(const Config&)> validator)
    {
        schema_.add_validator(std::move(validator));
        return *this;
    }

    /**
     * @brief Exports a Schema::Tagged describing the discriminator and all cases.
     * @return A schema with independent immediate case fields; deeper schema pointers
     *         retain shared ownership. Does not construct application objects.
     * @throws Error If no cases have been added.
     */
    Schema schema() const
    {
        require_cases();
        auto result = schema_;
        for (auto& [tag, alternative] : result.tagged->alternatives)
            alternative = std::make_shared<Schema>(*alternative);
        return result;
    }

    /**
     * @brief Validates input, constructs its selected payload, and wraps it in ValueType.
     * @param config Source table containing the discriminator and payload; left unchanged.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return The constructed payload in the adapter's storage.
     * Validators run once before construction. Payload constructors receive normalized
     * fields with the discriminator removed. Adapter and constructor exceptions propagate.
     * @throws Error For an empty binding, missing/invalid/unknown tags, or invalid payloads.
     */
    ValueType from_config(const Config& config, const ReadContext& context = {}) const
    {
        require_cases();
        return construct_normalized(Config(config.values(), schema_), context);
    }

    /**
     * @brief Implements converter reading for the selected storage type.
     * @param view Borrowed table with discriminator and payload; not retained.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An owned ValueType containing the constructed payload.
     * @throws Error For invalid input or an empty binding. Construction and wrapping
     *               failures are nested with the input location.
     * Used by config.get<ValueType>(name, binding) and container composition.
     */
    ValueType read(ValueView view, const ReadContext& context = {}) const
    {
        require_cases();
        view.as_table();
        Config validated(view.value().get<TableValue>(), schema_, std::string{view.path()});
        try
        {
            return construct_normalized(std::move(validated), context, std::string{view.path()});
        }
        catch (...)
        {
            std::throw_with_nested(
                detail::ValueError(detail::value_location(view.path()) + ": construction failed."));
        }
    }

    /**
     * @brief Writes the unique matching case and its discriminator to an owning Value.
     * @tparam T Deduced source type; must be exactly ValueType. This prevents implicit
     *           wrapping of a surrounding container in storage such as std::any.
     * @param value Stored payload, borrowed without transferring ownership.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return Validated table output, equivalent to to_config(value).
     * @throws Error For no matching case, ambiguous cases, or invalid output.
     */
    template <typename T>
        requires std::same_as<T, ValueType>
    Value write(const T& value, const WriteContext& context = {}) const
    {
        return Value{to_config(value, context).values()};
    }

    /**
     * @brief Finds the unique matching case, serializes it, and adds its tag.
     * @param value Stored application value, passed to the adapter's get_if<T>().
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return An independent Config containing the validated payload and discriminator.
     * All matching checks complete before any payload getters or validators run.
     * Checked pointers are borrowed only during this call; adapters must keep them
     * valid while the input value is alive and unchanged. Payload validators run
     * before tagged validators. Exceptions from adapters/getters/converters propagate.
     * @throws Error For an empty binding, no matching case, multiple matches, or invalid data.
     */
    Config to_config(const ValueType& value, const WriteContext& context = {}) const
    {
        require_cases();
        const Case* selected = nullptr;
        const std::string* selected_tag = nullptr;
        const void* selected_payload = nullptr;
        for (const auto& [tag, entry] : cases_)
        {
            if (const auto* payload = entry.target(storage_, value))
            {
                if (selected)
                    throw Error("Ambiguous tagged value for discriminator '" + discriminator_ +
                                "': multiple registered cases match");
                selected = &entry;
                selected_tag = &tag;
                selected_payload = payload;
            }
        }
        if (!selected)
            throw Error("No registered case matches tagged value for discriminator '" +
                        discriminator_ + "'");
        auto payload = selected->serialize(selected_payload, context);
        payload.emplace(discriminator_, to_value(*selected_tag));
        return Config(payload, schema_);
    }

   private:
    ValueType construct_normalized(Config validated, const ReadContext& context,
                                   const std::string& path = "") const
    {
        const auto tag = validated.get<std::string>(discriminator_);
        return find_case(tag).construct(storage_, std::move(validated), path, context);
    }

    void require_cases() const
    {
        if (cases_.empty())
            throw Error("A tagged table needs at least one alternative");
    }

    struct Case
    {
        std::function<ValueType(const Storage&, Config, const std::string&, const ReadContext&)>
            construct;
        std::function<const void*(const Storage&, const ValueType&)> target;
        // Only receives the non-null pointer returned by this same case's target.
        std::function<TableValue(const void*, const WriteContext&)> serialize;
    };

    const Case& find_case(const std::string& tag) const
    {
        const auto it = cases_.find(tag);
        if (it == cases_.end())
            throw Error("Unknown tag '" + tag + "' for discriminator '" + discriminator_ + "'");
        return it->second;
    }

    std::string discriminator_;
    Storage storage_;
    std::unordered_map<std::string, Case> cases_;
    Schema schema_;
};

/**
 * @brief Starts a tagged binding returning the specified application value type.
 * @tparam ValueType Complete result type, such as std::any or std::unique_ptr<Base>.
 * @tparam Storage Owned storage adapter, inferred when supplied explicitly.
 * @param discriminator Config key owned by this binding, commonly "kind" or "type".
 * @param storage Wraps and accesses payloads; defaults to tagged_storage<ValueType>.
 * @return An empty binding; register payloads with add_case().
 * @throws Error If discriminator is empty.
 * @code
 * auto frames = tagged<std::unique_ptr<MoleculeFrame>>("kind")
 *     .add_case("three_atom", three_atom_binding())
 *     .add_case("water_frame", water_frame_binding());
 * auto frame = frames.from_config(config); // std::unique_ptr<MoleculeFrame>
 * auto saved = frames.to_config(frame);    // Includes "kind".
 * @endcode
 */
template <typename ValueType, typename Storage = tagged_storage<ValueType>>
TaggedBinding<ValueType, Storage> tagged(std::string discriminator, Storage storage = {})
{
    // Match TaggedBinding's copy-only adapter support at this extra by-value boundary.
    return TaggedBinding<ValueType, Storage>(std::move(discriminator),
                                             std::move_if_noexcept(storage));
}
}  // namespace tiny_schema
