// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Named schema fields with fluent defaults, constraints, and container declarations.
 */
#include "value_core.hpp"

namespace tiny_schema
{
namespace detail
{
/** @internal @brief Keeps optional fields and defaulted fields mutually exclusive. */
inline void check_optional_default(std::string_view name, bool optional, bool has_default)
{
    // Optional fields permit explicit null; defaults fill absent keys. Combining them
    // would let an empty std::optional become the default after a TOML round trip:
    // TOML omits the null entry, then loading inserts the default for the missing key.
    if (optional && has_default)
        throw Error("Field '" + std::string{name} +
                    "' cannot be both optional and defaulted: a default already handles an "
                    "absent key; use optional() to preserve absence instead");
}
}  // namespace detail

/** @brief Tag for an element specification that has no table key of its own. */
struct NoNameTag
{
};

/** @brief Pass to a scalar field factory for use inside Field::Array or Field::Map. */
inline constexpr NoNameTag no_name{};

/**
 * @brief One named table field, including its type, defaults, and constraints.
 *
 * Float, Int, Bool, and String declare concrete scalars; Scalar and Number accept
 * several scalar kinds; Any accepts raw value trees. Table declares fixed nested keys;
 * Map declares arbitrary string keys with a shared value type; Array (or array())
 * declares repeated values. Fields without defaults are required unless optional;
 * optional fields also accept an explicit Null value.
 * Optional fields cannot have defaults; the fluent modifiers reject that combination.
 * Fluent modifiers mutate this Field and return Field& for chaining. Factories
 * return a new Field by value. Most declaration consistency checks occur when
 * Schema::validate(), Config construction, or a binding's field() uses the result.
 */
struct Field
{
    std::string m_name;
    Type m_type;
    // Used by the constrained Array overload; the unnamed field describes each element.
    std::shared_ptr<Field> m_array_element_field;
    bool m_unnamed = false;
    bool m_optional = false;
    std::optional<std::string> m_label = std::nullopt;
    std::optional<std::string> m_description = std::nullopt;
    std::optional<Value> m_default_value = std::nullopt;
    std::optional<tiny_schema::Scalar> m_min = std::nullopt;
    std::optional<tiny_schema::Scalar> m_max = std::nullopt;
    bool m_min_exclusive = false;
    bool m_max_exclusive = false;
    std::optional<int> m_min_elements = std::nullopt;
    std::optional<int> m_max_elements = std::nullopt;
    std::optional<std::vector<tiny_schema::Scalar>> m_allowed_values = std::nullopt;

    /**
     * @brief Declares a named entry using a reusable type description.
     * @param name Literal table key; must be nonempty and unique in its schema.
     * @param type Scalar, array, table, or tagged representation of the value.
     * Prefer Float/Int/Bool/String or the container factories for common declarations.
     */
    Field(std::string name, Type type) : m_name(std::move(name)), m_type(std::move(type)) {}

    /**
     * @brief Declares an unnamed array-element or map-entry specification.
     * @param type Scalar or nested scalar-array type to constrain.
     * Pass no_name as the first argument. Unnamed fields cannot be direct schema
     * entries, optional, or defaulted; use them in the Field overload of Array/Map.
     */
    Field(NoNameTag, Type type) : m_type(std::move(type)), m_unnamed(true) {}

    /** @brief Declares an arbitrary value tree, copied unchanged during normalization. */
    static Field Any(const std::string& name)
    {
        return Field{name, Type::any()};
    }

    /** @brief Declares a scalar of any kind, without scalar-kind coercion. */
    static Field Scalar(const std::string& name)
    {
        return Field{name, Type::scalar()};
    }

    /** @brief Declares a scalar accepting any of the supplied kinds. */
    static Field Scalar(const std::string& name, std::initializer_list<SingleParameterKind> kinds)
    {
        return Field{name, Type::scalar(kinds)};
    }

    /** @brief Declares an unnamed scalar choice for constrained arrays or maps. */
    static Field Scalar(NoNameTag, std::initializer_list<SingleParameterKind> kinds = {
                                       FloatKind{}, IntKind{}, BoolKind{}, StringKind{}})
    {
        return Field{no_name, Type::scalar(kinds)};
    }

    /** @brief Declares an integer or floating-point scalar; booleans are rejected. */
    static Field Number(const std::string& name)
    {
        return Field{name, Type::number()};
    }

    /** @brief Declares an unnamed numeric scalar choice for constrained arrays or maps. */
    static Field Number(NoNameTag)
    {
        return Field{no_name, Type::number()};
    }

    /**
     * @brief Declares a nested table with its own fields, defaults, and validators.
     * @param name Key of the containing table entry.
     * @param schema Child schema, copied into the type description.
     * @return A required table field. To allow a missing table and apply its child
     *         defaults, use .default_empty().
     * Nested schema pointers retain shared ownership when schema is copied.
     */
    static Field Table(const std::string& name, const Schema& schema)
    {
        return Field{name, Type::table(schema)};
    }

    /**
     * @brief Declares a table using a symbolic schema reference.
     * @param name Key of the recursive child table.
     * @param reference Schema::self or Schema::ref(name). Use optional() to end a chain.
     */
    template <typename Reference>
        requires std::same_as<Reference, RefType>
    static Field Table(const std::string& name, Reference reference)
    {
        return Field{name, Type::table(std::move(reference))};
    }

    /**
     * @brief Declares a table whose arbitrary string keys share one value type.
     * @param name Key of the map in its containing table.
     * @param value_type Representation checked for every map value.
     * @return A required map field; an empty map is valid unless another rule rejects it.
     * For per-value scalar constraints use the unnamed-Field overload instead.
     * Example: Field::Map("counts", Type::single(IntKind{})).
     */
    static Field Map(const std::string& name, const Type& value_type)
    {
        return Field{name, Type::table(detail::make_open_table_schema(value_type))};
    }

    /**
     * @brief Declares arbitrary string keys with the same constrained scalar/array value.
     * @param name Key of the map in its containing table.
     * @param entry_field Unnamed scalar or scalar-array field created with no_name.
     *                    Its bounds, allowed values, and array lengths apply to each entry.
     * @return A required map field owning a copy of the entry specification.
     * @throws Error If entry_field is named, optional, defaulted, or table-valued.
     * Example: Field::Map("weights", Field::Float(no_name).min(0.0)).
     */
    static Field Map(const std::string& name, const Field& entry_field);

    /**
     * @brief Declares arbitrary string keys whose values are tables with a shared schema.
     * @param name Key of the map in its containing table.
     * @param schema Schema applied independently to each entry's table.
     * @return A required map field. Keys are application-selected names, not schema fields.
     * Example: Field::Map("presets", preset_binding.schema()).
     */
    static Field Map(const std::string& name, const Schema& schema)
    {
        return Field{name, Type::table(detail::make_open_table_schema(Type::table(schema)))};
    }

    /** @brief Declares a map of referenced tables; self denotes the implicit map schema. */
    template <typename Ref>
        requires std::same_as<Ref, RefType>
    static Field Map(const std::string& name, Ref reference)
    {
        return Map(name, Type::table(std::move(reference)));
    }

    /**
     * @brief Declares an ordered array with a reusable element type.
     * @param name Key of the array in its containing table.
     * @param parameter_type Type required for each element, including nested containers.
     * @return A required array field with no fixed length. Add min_elements()/max_elements()
     *         to constrain the outer length, or default_empty() to default it to [].
     */
    static Field Array(const std::string& name, const Type& parameter_type)
    {
        return Field{name, Type::array(parameter_type)};
    }

    /**
     * @brief Declares an array of constrained scalar or scalar-array elements.
     * @param name Key of the outer array.
     * @param element_field Unnamed field made with no_name; its constraints apply
     *                      independently to each element, including inner array lengths.
     * @return A required array field owning a copy of the element specification.
     * @throws Error If element_field is named, optional, defaulted, or table-valued.
     * Example: Field::Array("levels", Field::Int(no_name).min(0)).
     */
    static Field Array(const std::string& name, const Field& element_field);

    /**
     * @brief Declares an ordered array of tables with a shared schema.
     * @param name Key of the array in its containing table.
     * @param schema Schema applied to every element's fields, defaults, and validators.
     * @return A required array field; equivalent to Field::Table(name, schema).array().
     */
    static Field Array(const std::string& name, const Schema& schema)
    {
        return Field{name, Type::array(Type::table(schema))};
    }

    /**
     * @brief Declares child tables using a symbolic schema reference.
     * @param name Key of the recursive array.
     * @param reference Schema::self or Schema::ref(name). Empty arrays terminate recursion.
     * Example: Field::Array("children", Schema::self).default_empty().
     */
    template <typename Reference>
        requires std::same_as<Reference, RefType>
    static Field Array(const std::string& name, Reference reference)
    {
        return Field{name, Type::array(Type::table(std::move(reference)))};
    }

    /**
     * @brief Declares a scalar using an explicit kind tag.
     * @param name Literal table key.
     * @param kind FloatKind{}, IntKind{}, BoolKind{}, or StringKind{}.
     * @return A required scalar field. The named scalar factories are convenient shortcuts.
     */
    static Field Single(const std::string& name, const SingleParameterKind& kind)
    {
        return Field{name, Type::single(kind)};
    }

    /**
     * @brief Creates a scalar element specification rather than a named table field.
     * @param kind Scalar kind to require for each array element or map value.
     * @return An unnamed field to constrain and pass to Array/Map. Pass no_name first.
     */
    static Field Single(NoNameTag, const SingleParameterKind& kind)
    {
        return Field{no_name, Type::single(kind)};
    }

    /**
     * @brief Declares a double-precision floating-point scalar.
     * @param name Literal table key.
     * @return A required field. Validation requires a finite floating value, not an integer.
     * Use floating bounds/defaults, e.g. Float("step").min(0.0).default_value(0.1).
     */
    inline static auto Float(const std::string& name)
    {
        return Field::Single(name, FloatKind{});
    }

    /**
     * @brief Creates an unnamed floating-point specification for Array/Map.
     * @return A field that can carry per-entry constraints, e.g. Float(no_name).min(0.0).
     * Pass no_name; the result cannot be a direct Schema field.
     */
    inline static auto Float(NoNameTag)
    {
        return Field::Single(no_name, FloatKind{});
    }

    /**
     * @brief Declares a signed 64-bit integer scalar.
     * @param name Literal table key.
     * @return A required field; floating and boolean values are not accepted as integers.
     * Example: Int("steps").min(0).default_value(100).
     */
    inline static auto Int(const std::string& name)
    {
        return Field::Single(name, IntKind{});
    }

    /**
     * @brief Creates an unnamed integer specification for Array/Map.
     * @return A field that can carry per-entry constraints, e.g. Int(no_name).min(0).
     * Pass no_name; the result cannot be a direct Schema field.
     */
    inline static auto Int(NoNameTag)
    {
        return Field::Single(no_name, IntKind{});
    }

    /**
     * @brief Declares a boolean scalar without numeric coercion.
     * @param name Literal table key.
     * @return A required field; use .default_value(false) to allow omission.
     */
    inline static auto Bool(const std::string& name)
    {
        return Field::Single(name, BoolKind{});
    }

    /**
     * @brief Creates an unnamed boolean specification for Array/Map.
     * @return A boolean element field. Pass no_name as its argument.
     */
    inline static auto Bool(NoNameTag)
    {
        return Field::Single(no_name, BoolKind{});
    }

    /**
     * @brief Declares an owning string scalar.
     * @param name Literal table key.
     * @return A required field; allowed_values({"a", "b"}) can restrict its contents.
     */
    inline static auto String(const std::string& name)
    {
        return Field::Single(name, StringKind{});
    }

    /**
     * @brief Creates an unnamed string specification for Array/Map.
     * @return A string element field, e.g. String(no_name).allowed_values({"a", "b"}).
     * Pass no_name; the result cannot be a direct Schema field.
     */
    inline static auto String(NoNameTag)
    {
        return Field::Single(no_name, StringKind{});
    }

    /**
     * @brief Allows this key to be absent without inserting a value.
     * @return This field, for chaining.
     * @throws Error If this field already has a default; defaults already handle absence.
     * Use Config::contains() before reading; automatic bindings retain the C++ initial
     * value for missing entries. Explicit Null is accepted; other present values are
     * validated normally.
     */
    Field& optional()
    {
        detail::check_optional_default(m_name, true, m_default_value.has_value());
        m_optional = true;
        return *this;
    }

    /**
     * @brief Stores descriptive metadata for applications inspecting the schema.
     * @param label Text to store, or std::nullopt to remove the label.
     * @return This field. The label does not affect validation or error messages.
     */
    Field& label(std::optional<std::string> label)
    {
        this->m_label = std::move(label);
        return *this;
    }

    /**
     * @brief Stores descriptive text for applications inspecting the schema.
     * @param description Text to store, or std::nullopt to remove the description.
     * @return This field. The description does not affect validation or error messages.
     */
    Field& description(std::optional<std::string> description)
    {
        this->m_description = std::move(description);
        return *this;
    }

    /**
     * @brief Wraps the current type in another array dimension.
     * @param exact_elements Required length of this dimension, or std::nullopt for any length.
     * @param rectangular When elements are arrays, require equal lengths along the
     *                    next dimension. Consecutive rectangular levels share their
     *                    extents across the entire subtree. Use tensor() for every level.
     * @return This field. Repeated calls add dimensions from innermost to outermost.
     * Scalar bounds/allowed values still apply to scalar leaves. Defaults and existing
     * length constraints remain on this field, so ensure they match its resulting type.
     * Unnamed element constraints keep their original depth inside the new dimension.
     * Example: Float("matrix").array(3).array(2, true) describes two rows of three.
     */
    Field& array(std::optional<std::size_t> exact_elements = std::nullopt, bool rectangular = false)
    {
        auto type = Type::array(m_type, exact_elements, rectangular);
        auto element = m_array_element_field;
        if (element)
        {
            // The previous array becomes an element; its own element constraints
            // must move with it rather than applying to the newly wrapped level.
            element = std::make_shared<Field>(no_name, m_type);
            element->m_array_element_field = m_array_element_field;
        }
        m_type = std::move(type);
        m_array_element_field = std::move(element);
        return *this;
    }

    /**
     * @brief Converts a scalar declaration into rectangular nested arrays.
     * @param extents Nonempty dimension list, outermost first; each entry is an
     *                exact length or Extent::Dynamic for an unconstrained length.
     * @return This field, retaining its scalar kind and leaf constraints.
     * @throws Error If extents is empty or the field is already an array/table.
     * Example: Float("positions").tensor({Extent::Dynamic, 3}).min(0.0).
     * Empty dimensions have no children on which to enforce deeper extents.
     * Dynamic dimensions still have a common length across the whole tensor.
     * Failures identify the offending index and include the declared shape.
     */
    Field& tensor(std::initializer_list<Extent> extents)
    {
        return tensor(std::vector<Extent>{extents});
    }

    /**
     * @brief Converts a scalar field into a tensor with runtime-supplied exact dimensions.
     * @param extents Nonempty lengths in outermost-to-innermost order; zero is allowed.
     * @return This field. Use the Extent overload to allow dynamic dimensions.
     * @throws Error If extents is empty or this is not a scalar field.
     */
    Field& tensor(const std::vector<std::size_t>& extents)
    {
        std::vector<Extent> tensor_extents;
        tensor_extents.reserve(extents.size());
        for (const auto extent : extents) tensor_extents.emplace_back(extent);
        return tensor(tensor_extents);
    }

    /**
     * @brief Converts a scalar field into a tensor with exact and/or dynamic dimensions.
     * @param extents Nonempty outermost-first dimensions, copied during this call.
     * @return This field; each nested array level requires rectangular children.
     * @throws Error If extents is empty or this is not a scalar field.
     * @see tensor(std::initializer_list<Extent>)
     */
    Field& tensor(const std::vector<Extent>& extents)
    {
        if (extents.empty())
            throw Error("A tensor field needs at least one extent");
        if (!m_type.holds<SingleType>() && !m_type.holds<ScalarType>())
            throw Error("The fluent `tensor` modifier can only be used on a scalar field");

        for (auto extent = extents.rbegin(); extent != extents.rend(); ++extent)
            array(extent->size, true);
        return *this;
    }

    /**
     * @brief Creates a named rectangular tensor field.
     * @param name Literal table key.
     * @param extents Nonempty, outermost-first exact lengths or Extent::Dynamic entries.
     * @param kind Scalar leaf kind; defaults to FloatKind{}.
     * @return A required tensor field, equivalent to Single(name, kind).tensor(extents).
     * @throws Error If extents is empty.
     * Example: Field::Tensor("indices", {2, 3}, IntKind{}).
     */
    static Field Tensor(const std::string& name, std::initializer_list<Extent> extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        return Tensor(name, std::vector<Extent>{extents}, kind);
    }

    /**
     * @brief Creates a tensor from runtime-supplied exact dimensions.
     * @param name Literal table key.
     * @param extents Nonempty outermost-first dimension lengths; zero is allowed.
     * @param kind Scalar leaf kind, floating-point by default.
     * @return A required tensor field.
     * @throws Error If extents is empty.
     */
    static Field Tensor(const std::string& name, const std::vector<std::size_t>& extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        std::vector<Extent> tensor_extents;
        tensor_extents.reserve(extents.size());
        for (const auto extent : extents) tensor_extents.emplace_back(extent);
        return Tensor(name, tensor_extents, kind);
    }

    /**
     * @brief Creates a tensor from runtime-supplied exact/dynamic dimensions.
     * @param name Literal table key.
     * @param extents Nonempty outermost-first dimension specifications.
     * @param kind Scalar leaf kind, floating-point by default.
     * @return A required tensor field; input arrays must satisfy each declared dimension.
     * @throws Error If extents is empty.
     */
    static Field Tensor(const std::string& name, const std::vector<Extent>& extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        Field field = Field::Single(name, kind);
        field.tensor(extents);
        return field;
    }

    /**
     * @brief Describe a table selected by a string discriminator.
     * @param name Key of the tagged table in its parent.
     * @param discriminator Nonempty string key within that table used for dispatch.
     * @param alternatives Nonempty mapping from nonempty tags to payload-only schemas.
     * @return A required table field using Schema::Tagged(discriminator, alternatives).
     * @throws Error For empty tags/discriminator, a tagged payload schema, or a payload
     *               that declares the discriminator itself.
     * @details The supplied schemas describe payload fields. The discriminator field is inserted
     * automatically and constrained to the corresponding alternative name.
     */
    static Field Tagged(const std::string& name, const std::string& discriminator,
                        const std::unordered_map<std::string, Schema>& alternatives);

    /**
     * @brief Uses an empty array or table when this field is absent.
     * @return This field. Arrays default to []; tables (including maps and schema
     *         references) default to {}. Child defaults and validation apply normally.
     * @throws Error Immediately if this is not an array or table field, is optional,
     *               or explicitly describes a tagged table.
     * Length constraints and required child fields can still reject the default.
     * Tagged tables need a discriminator, so use an explicit table default for those.
     * Examples: String("labels").array().default_empty(), Table("output", schema).default_empty().
     */
    // Defined after Schema is complete so ordinary table descriptors can be checked for tagging.
    Field& default_empty();

    /**
     * @brief Sets the scalar inserted when this field's key is absent.
     * @param value Scalar of an accepted kind; copied into the field.
     * @return This field. The default makes an absent key valid without optional().
     * @throws Error If this field is optional.
     * Schema validation checks its kind and constraints; the setter does not coerce it.
     */
    Field& default_value(const tiny_schema::Scalar& value)
    {
        return default_value(Value{value});
    }

    /**
     * @brief Sets an owning string default for an absent field.
     * @param value Text moved into the declaration; valid only for a string field.
     * @return This field. The default must satisfy allowed_values(), if present.
     * @throws Error If this field is optional.
     */
    Field& default_value(std::string value)
    {
        return default_value(tiny_schema::Scalar{std::move(value)});
    }

    /**
     * @brief Sets a numeric or boolean default using the corresponding scalar storage.
     * @tparam T Arithmetic argument type, inferred from value.
     * @param value Default; integers use int64_t storage, floats use double, booleans stay bool.
     * @return This field. Use 1.0 for a Float field and 1 for an Int field; kinds are distinct.
     * @throws Error If this field is optional or an integral argument is outside the
     *               signed 64-bit range.
     * The schema later checks the default against its kind and constraints.
     */
    template <typename T>
        requires(std::is_arithmetic_v<T>)
    Field& default_value(T value)
    {
        if constexpr (std::is_same_v<T, bool>)
        {
            return default_value(tiny_schema::Scalar{value});
        }
        else if constexpr (std::is_floating_point_v<T>)
        {
            return default_value(tiny_schema::Scalar{static_cast<double>(value)});
        }
        else
        {
            if (!detail::integral_in_range<std::int64_t>(value))
                throw Error(
                    "Integral value is outside tiny_schema's supported signed 64-bit range");
            return default_value(tiny_schema::Scalar{static_cast<std::int64_t>(value)});
        }
    }

    /**
     * @brief Copies a C string as the default for an absent string field.
     * @param value Non-null, null-terminated text; only needed during this call.
     * @return This field. Use this overload directly with string literals.
     * @throws Error If this field is optional.
     */
    Field& default_value(const char* value)
    {
        // Diagnose null before constructing std::string, whose pointer constructor requires text.
        if (!value)
            throw Error("Field '" + m_name + "': a string default cannot be a null pointer");
        return default_value(std::string{value});
    }

    /**
     * @brief Copies an arbitrary value tree to use when the field is absent.
     * @param default_value Scalar, array, or table matching this field's representation.
     * @return This field. Nested defaults and table validators run when the value is
     *         normalized into a Config, including defaults inside an empty table.
     * @throws Error If this field is optional.
     * Example: Table("output", output_schema).default_value(make_table_value({})).
     */
    Field& default_value(const Value& default_value)
    {
        return this->default_value(std::optional<Value>{default_value});
    }

    /**
     * @brief Sets or removes a default value tree.
     * @param default_value Value to move into the declaration, or std::nullopt to clear it.
     * @return This field. Clearing a default leaves optionality unchanged and allows
     *         a later call to optional().
     * @throws Error If this field is optional and the supplied default is nonempty.
     */
    Field& default_value(std::optional<Value> default_value)
    {
        detail::check_optional_default(m_name, m_optional, default_value.has_value());
        m_default_value = std::move(default_value);
        return *this;
    }

    /**
     * @brief Sets an inclusive lower bound on every numeric scalar leaf.
     * @param min Bound of an accepted numeric kind, or std::nullopt to remove it.
     * @return This field; replaces any previous min()/greater_than() bound.
     * Applies through scalar arrays, not across tables. Use min(0.0) for Float and
     * min(0) for Int. Number accepts either numeric bound kind. Comparisons are exact,
     * without a tolerance and without rounding large integers to floating point.
     * @throws Error Immediately for a nonempty bound on a field without scalar leaves.
     * Schema validation also rejects nonnumeric fields, mismatched bound kinds, and
     * nonfinite bounds. Use std::nullopt for an unbounded side.
     */
    Field& min(std::optional<tiny_schema::Scalar> min)
    {
        if (min.has_value() && !detail::scalar_leaf_type(m_type))
            throw Error("`min` is not valid for table-valued parameter '" + m_name + "'");
        this->m_min = std::move(min);
        m_min_exclusive = false;
        return *this;
    }

    /**
     * @brief Sets an inclusive upper bound on every numeric scalar leaf.
     * @param max Bound of an accepted numeric kind, or std::nullopt to remove it.
     * @return This field; replaces any previous max()/less_than() bound.
     * Applies through scalar arrays; use max(1.0) for Float. Number accepts either
     * numeric bound kind.
     * @throws Error Immediately for a nonempty bound on a field without scalar leaves.
     * Schema validation also rejects nonnumeric fields, mismatched bound kinds, and
     * nonfinite bounds. Use std::nullopt for an unbounded side.
     */
    Field& max(std::optional<tiny_schema::Scalar> max)
    {
        if (max.has_value() && !detail::scalar_leaf_type(m_type))
            throw Error("`max` is not valid for table-valued parameter '" + m_name + "'");
        this->m_max = std::move(max);
        m_max_exclusive = false;
        return *this;
    }

    /**
     * @brief Sets an exclusive lower bound on numeric scalar leaves.
     * @param bound Accepted numeric scalar that every leaf must exceed, or std::nullopt.
     * @return This field; replaces min() or a prior greater_than().
     * Has min()'s type rules and errors. Example: Float("scale").greater_than(0.0).
     */
    Field& greater_than(std::optional<tiny_schema::Scalar> bound)
    {
        min(std::move(bound));
        m_min_exclusive = true;
        return *this;
    }

    /**
     * @brief Sets an exclusive upper bound on numeric scalar leaves.
     * @param bound Accepted numeric scalar that every leaf must be below, or std::nullopt.
     * @return This field; replaces max() or a prior less_than().
     * Has max()'s type rules and errors. Example: Float("fraction").less_than(1.0).
     */
    Field& less_than(std::optional<tiny_schema::Scalar> bound)
    {
        max(std::move(bound));
        m_max_exclusive = true;
        return *this;
    }

    /**
     * @brief Requires a minimum length for this field's outermost array.
     * @param min_elements Nonnegative inclusive minimum, or std::nullopt to clear it.
     * @return This field. Counts elements, not flattened leaves or map entries.
     * @throws Error For a nonempty bound on a non-array field. Schema validation
     *               rejects negative bounds or a minimum greater than the maximum.
     * Example: Int("atoms").array().min_elements(1).
     */
    Field& min_elements(std::optional<int> min_elements)
    {
        if (min_elements.has_value() && !m_type.holds<ArrayType>())
            throw Error("`min_elements` is only valid for array parameter '" + m_name + "'");
        this->m_min_elements = min_elements;
        return *this;
    }

    /**
     * @brief Limits the length of this field's outermost array.
     * @param max_elements Nonnegative inclusive maximum, or std::nullopt to clear it.
     * @return This field. Inner lengths need element specifications or tensor extents.
     * @throws Error For a nonempty bound on a non-array field. Schema validation
     *               rejects negative bounds or a maximum smaller than the minimum.
     */
    Field& max_elements(std::optional<int> max_elements)
    {
        if (max_elements.has_value() && !m_type.holds<ArrayType>())
            throw Error("`max_elements` is only valid for array parameter '" + m_name + "'");
        this->m_max_elements = max_elements;
        return *this;
    }

    /**
     * @brief Restricts each scalar leaf to an explicit set of values.
     * @param values Scalars of accepted kinds copied into the declaration; an empty list
     *               rejects every scalar leaf. Matching compares both kind and value.
     * @return This field, replacing any previous allowed set.
     * @throws Error Immediately for fields without scalar leaves; schema validation rejects
     *               entries with a disallowed scalar kind or a nonfinite floating-point
     *               value. Applies through scalar arrays.
     * Example: Int("order").allowed_values({1, 2, 4}).
     */
    Field& allowed_values(std::initializer_list<tiny_schema::Scalar> values)
    {
        if (!detail::scalar_leaf_type(m_type))
            throw Error("`allowed_values` is not valid for table-valued parameter '" + m_name +
                        "'");
        this->m_allowed_values = std::vector<tiny_schema::Scalar>{values};
        return *this;
    }

    /**
     * @brief Restricts string leaves using copied string literals or C strings.
     * @param values Non-null, null-terminated strings to permit; matching is exact.
     * @return This field, replacing the previous allowed set.
     * Has the scalar overload's validation rules. Example: String("mode").allowed_values({"a",
     * "b"}).
     */
    Field& allowed_values(std::initializer_list<const char*> values)
    {
        std::vector<tiny_schema::Scalar> converted;
        converted.reserve(values.size());
        for (const char* value : values)
        {
            // An allowed string must contain text; nullptr is not a spelling of a null Value.
            if (!value)
                throw Error("Field '" + m_name + "': an allowed string cannot be a null pointer");
            converted.emplace_back(std::string{value});
        }
        return allowed_values(std::move(converted));
    }

    /**
     * @brief Sets a runtime-built set of permitted scalar values.
     * @param values Scalars of accepted kinds; duplicates are harmless.
     * @return This field. The set applies to each scalar leaf, including inside arrays.
     * @throws Error Immediately for fields without scalar leaves; schema validation rejects
     *               a disallowed scalar kind or a nonfinite floating-point value.
     *               An empty set permits no scalar value.
     */
    Field& allowed_values(std::vector<tiny_schema::Scalar> values)
    {
        if (!detail::scalar_leaf_type(m_type))
            throw Error("`allowed_values` is not valid for table-valued parameter '" + m_name +
                        "'");
        this->m_allowed_values = std::move(values);
        return *this;
    }
};

inline Field Field::Array(const std::string& name, const Field& element_field)
{
    if (!element_field.m_unnamed)
        throw Error("An array element field must be created with `no_name` as its name");
    if (element_field.m_default_value.has_value() || element_field.m_optional)
        throw Error("An unnamed field cannot have a default or be optional");
    if (!detail::scalar_leaf_type(element_field.m_type))
        throw Error("A constrained array element must contain scalar values or arrays");

    Field result{name, Type::array(element_field.m_type)};
    result.m_array_element_field = std::make_shared<Field>(element_field);
    return result;
}

}  // namespace tiny_schema
