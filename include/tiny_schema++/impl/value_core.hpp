// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Format-independent value storage, schema type descriptors, and diagnostic errors.
 */
#include <array>
#include <algorithm>
#include <bit>
#include <concepts>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace tiny_schema
{
/**
 * @brief Library error for invalid declarations, values, conversions, and I/O.
 * Construct with a message, or catch as std::exception. Errors may nest the
 * original exception; format_error() includes the complete available cause chain.
 */
class Error : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

namespace detail
{
struct SchemaCopier;

/** @internal @brief Rejects back edges while permitting repeated shared declarations. */
template <typename T>
class ActiveDeclaration
{
   public:
    ActiveDeclaration(std::unordered_set<const T*>& active, const T& node, const char* message)
        : active_(active), node_(&node)
    {
        if (!active_.insert(node_).second)
            throw Error(message);
    }
    ~ActiveDeclaration()
    {
        active_.erase(node_);
    }
    ActiveDeclaration(const ActiveDeclaration&) = delete;
    ActiveDeclaration& operator=(const ActiveDeclaration&) = delete;

   private:
    std::unordered_set<const T*>& active_;
    const T* node_;
};

/** @internal @brief Tests storage membership without instantiating std::get. */
template <typename T, typename Variant>
inline constexpr bool variant_contains_v = false;

template <typename T, typename... Alternatives>
inline constexpr bool variant_contains_v<T, std::variant<Alternatives...>> =
    (std::is_same_v<T, Alternatives> || ...);

/** @internal @brief Checks visitor signatures before instantiating std::visit's dispatch. */
template <typename Visitor, typename First, typename... Rest>
decltype(auto) visit_storage(Visitor&& visitor, const std::variant<First, Rest...>& storage)
{
    constexpr bool callable = std::is_invocable_v<Visitor, const First&> &&
                              (std::is_invocable_v<Visitor, const Rest&> && ...);
    static_assert(callable,
                  "tiny_schema: visit() requires a visitor accepting every storage alternative");
    if constexpr (callable)
    {
        constexpr bool same_result = (std::is_same_v<std::invoke_result_t<Visitor, const First&>,
                                                     std::invoke_result_t<Visitor, const Rest&>> &&
                                      ...);
        static_assert(same_result,
                      "tiny_schema: visit() requires the same return type and reference category "
                      "for every alternative");
        if constexpr (same_result)
            return std::visit(std::forward<Visitor>(visitor), storage);
    }
}

/** @internal @brief Unevaluated return-conversion check, including immovable prvalues. */
template <typename T>
void accept_return(T);

/** @internal @brief Appends nested exception messages with indentation. */
inline void append_formatted_error(std::string& output, const std::exception& error,
                                   std::size_t depth)
{
    if (depth != 0)
    {
        output.append(depth * 2, ' ');
        output += "caused by: ";
    }
    // A diagnostic may include its own shape/details. Indent continuation lines
    // along with the nested cause so file and application context remain readable.
    std::string_view message = error.what();
    while (!message.empty())
    {
        const auto newline = message.find('\n');
        if (newline == std::string_view::npos)
        {
            output += message;
            break;
        }
        output += message.substr(0, newline + 1);
        message.remove_prefix(newline + 1);
        if (!message.empty())
            output.append(depth * 2, ' ');
    }

    try
    {
        // throw_with_nested() is also legal outside a catch handler, in which
        // case rethrow_nested() would terminate because there is no saved cause.
        if (const auto* nested = dynamic_cast<const std::nested_exception*>(&error))
            if (const auto cause = nested->nested_ptr())
                std::rethrow_exception(cause);
    }
    catch (const std::exception& nested)
    {
        output += "\n";
        append_formatted_error(output, nested, depth + 1);
    }
    catch (...)
    {
        output += "\n";
        output.append((depth + 1) * 2, ' ');
        output += "caused by: <non-standard exception>";
    }
}
}  // namespace detail

/**
 * @brief Formats an exception and its nested causes into readable multiline text.
 * @param error Any standard exception, commonly a caught tiny_schema::Error.
 * @return An owning string beginning with error.what(), followed by indented causes.
 * A nested non-standard exception is identified without inspecting its value.
 * @code
 * try { load_configuration(); }
 * catch (const std::exception& error) {
 *     std::cerr << tiny_schema::format_error(error) << '\n';
 * }
 * @endcode
 */
inline std::string format_error(const std::exception& error)
{
    std::string output;
    detail::append_formatted_error(output, error, 0);
    return output;
}

// Configuration follows a three-stage flow:
//
// 1. A parser converts its input into format-independent Value objects.
// 2. A Schema describes the expected keys, types, defaults, constraints, and cross-field rules.
// 3. Config applies the schema once and provides typed access to the result.
//
// Typical use:
//
//   Schema schema{
//       Field::Float("temperature").min(0.0),
//       Field::String("labels").array().default_empty()};
//   Config params(raw_table, schema, "simulation");
//   double temperature = params.get<double>("temperature");
//
// Nested tables, arrays of tables, and string-keyed maps are built from the same primitives.

/// @brief Floating-point schema kind, stored as double.
struct FloatKind
{
    using value_t = double;
    static constexpr std::string_view name = "Float";
};

/// @brief Integer schema kind, stored as signed 64-bit values without floating coercion.
struct IntKind
{
    using value_t = std::int64_t;
    static constexpr std::string_view name = "Int";
};

/// @brief Boolean schema kind, distinct from integers.
struct BoolKind
{
    using value_t = bool;
    static constexpr std::string_view name = "Bool";
};

/// @brief String schema kind, stored as an owning std::string.
struct StringKind
{
    using value_t = std::string;
    static constexpr std::string_view name = "String";
};

/// @brief One of the four scalar-kind tags used by Field::Single and Type::single.
using SingleParameterKind = std::variant<FloatKind, IntKind, BoolKind, StringKind>;

namespace detail
{
inline constexpr std::array<SingleParameterKind, 4> scalar_kinds{FloatKind{}, IntKind{}, BoolKind{},
                                                                 StringKind{}};

/** @internal @brief Checks integral ranges, including character and extended integer types. */
template <std::integral To, std::integral From>
constexpr bool integral_in_range(From value)
{
    if constexpr (std::is_signed_v<From> && !std::is_signed_v<To>)
        if (value < 0)
            return false;
    if constexpr (std::numeric_limits<From>::digits <= std::numeric_limits<To>::digits)
        return true;
    else
    {
        if constexpr (std::is_signed_v<From> && std::is_signed_v<To>)
            if (value < static_cast<From>(std::numeric_limits<To>::lowest()))
                return false;
        return value <= static_cast<From>(std::numeric_limits<To>::max());
    }
}

/** @internal @brief Maps scalar storage types to their schema kind tags. */
template <typename T>
struct KindOf;

template <typename T>
    requires std::is_floating_point_v<T>
struct KindOf<T>
{
    using type = FloatKind;
};

template <typename T>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
struct KindOf<T>
{
    using type = IntKind;
};

template <>
struct KindOf<bool>
{
    using type = BoolKind;
};

template <>
struct KindOf<std::string>
{
    using type = StringKind;
};

template <typename T>
using KindOf_t = typename KindOf<std::decay_t<T>>::type;

}  // namespace detail

struct Type;

/// @brief Schema descriptor for one scalar kind; obtained from Type::single().
struct SingleType
{
    SingleParameterKind kind;
};

/// @brief A choice of scalar kinds, represented as a bit set without allocation.
struct ScalarType
{
    std::uint8_t kinds;

    bool accepts(const SingleParameterKind& kind) const
    {
        return (kinds & (1u << kind.index())) != 0;
    }
};

/// @brief Accepts any raw value tree without inspecting or transforming its contents.
struct AnyType
{
};

/// @brief Recursive array descriptor: element type, optional exact length, and row-width rule.
struct ArrayType
{
    std::shared_ptr<Type> element_type;
    std::optional<std::size_t> exact_elements = std::nullopt;
    bool rectangular = false;
};

/**
 * @brief An exact or dynamic tensor dimension used by Field::tensor/Tensor.
 * Numeric extents require exactly that length, including zero; Extent::Dynamic
 * allows any length. Rectangularity is still required across sibling rows.
 */
struct Extent
{
    struct DynamicTag
    {
    };

    inline static constexpr DynamicTag Dynamic{};

    std::optional<std::size_t> size;

    /** @brief Creates an exact dimension. @param extent Required length, including zero. */
    constexpr Extent(std::size_t extent) : size(extent) {}
    /** @brief Creates an unconstrained dimension; pass Extent::Dynamic. */
    constexpr Extent(DynamicTag) : size(std::nullopt) {}
};

// We have to forward declare `Schema` here, because
// the `table` parameter type has an internal schema as well
// but, Schema itself needs to know Type, creating
// a circular dependency
// We break it with this forward declaration and by using pointers to `Schema`,
// whenever we need a `Schema` within a `Type`
struct Schema;

/// @brief Table descriptor mapping discriminator strings to shared alternative schemas.
struct TaggedTableType
{
    std::string discriminator;
    std::unordered_map<std::string, std::shared_ptr<Schema>> alternatives;
};

/// @brief Table descriptor retaining a shared nested Schema.
struct TableType
{
    std::shared_ptr<Schema> schema;
};

/// @brief Symbolic table reference; no name denotes the containing schema (Schema::self).
struct RefType
{
    std::optional<std::string> name;
};

/**
 * @brief Schema type: scalar, scalar choice, any value, container, or schema reference.
 * Build with single(), scalar(), number(), any(), array(), table(), or tagged().
 * Copies share nested element/schema pointers. Use Field for names and constraints.
 */
struct Type
{
    /**
     * @brief Tests which descriptor is active without converting it.
     * @tparam T SingleType, ScalarType, AnyType, ArrayType, TableType, TaggedTableType, or RefType.
     * @return True when T is the active descriptor; useful before get<T>().
     */
    template <typename T>
    bool holds() const
    {
        constexpr bool valid = detail::variant_contains_v<T, decltype(value_)>;
        static_assert(valid, "tiny_schema: Type::holds<T>() requires a schema descriptor type");
        if constexpr (valid)
            return std::holds_alternative<T>(value_);
        else
            return false;
    }

    /**
     * @brief Borrows the active descriptor for schema introspection.
     * @tparam T SingleType, ScalarType, AnyType, ArrayType, TableType, TaggedTableType, or RefType.
     * @return A reference tied to this Type's lifetime and current storage.
     * @throws std::bad_variant_access If this Type does not hold T.
     */
    template <typename T>
    const T& get() const
    {
        constexpr bool valid = detail::variant_contains_v<T, decltype(value_)>;
        static_assert(valid, "tiny_schema: Type::get<T>() requires a schema descriptor type");
        if constexpr (valid)
            return std::get<T>(value_);
        else
            throw Error("Invalid schema descriptor type");
    }

    /**
     * @brief Dispatches a visitor to the active schema descriptor.
     * @tparam Visitor Callable handling const references to all descriptor types.
     * @param visitor Invoked once; all alternatives must produce the same return type.
     * @return The visitor's result, preserving its value/reference category.
     * Visitor exceptions propagate. A returned reference may borrow this Type's storage.
     */
    template <typename Visitor>
    decltype(auto) visit(Visitor&& visitor) const
    {
        return detail::visit_storage(std::forward<Visitor>(visitor), value_);
    }

    /**
     * @brief Creates a scalar type description.
     * @param kind FloatKind{}, IntKind{}, BoolKind{}, or StringKind{}.
     * @return A Type holding SingleType; no field name or scalar constraints are added.
     */
    static Type single(SingleParameterKind kind)
    {
        return Type{SingleType{kind}};
    }

    /** @brief Accepts any scalar, array, or table as an unchanged value tree. */
    static Type any()
    {
        return Type{AnyType{}};
    }

    /**
     * @brief Accepts any of the supplied scalar kinds, preserving the actual storage kind.
     * @param kinds Nonempty set of permitted kinds; defaults to all four scalar kinds.
     */
    static Type scalar(std::initializer_list<SingleParameterKind> kinds = {
                           FloatKind{}, IntKind{}, BoolKind{}, StringKind{}})
    {
        ScalarType result{0};
        for (const auto& kind : kinds)
            result.kinds |= static_cast<std::uint8_t>(1u << kind.index());
        if (result.kinds == 0)
            throw Error("A scalar type needs at least one kind");
        return Type{result};
    }

    /** @brief Accepts integers or floating-point numbers; booleans are not numbers. */
    static Type number()
    {
        return scalar({FloatKind{}, IntKind{}});
    }

    /**
     * @brief Creates an array type around an existing element type.
     * @param element Type required for each entry, copied/moved into shared storage.
     * @param exact_elements Exact outer length, or std::nullopt for unconstrained length.
     * @param rectangular Require equal lengths when immediate elements are arrays.
     * @return A Type holding ArrayType. Compose calls for nested arrays.
     */
    static Type array(Type element, std::optional<std::size_t> exact_elements = std::nullopt,
                      bool rectangular = false)
    {
        return Type{
            ArrayType{std::make_shared<Type>(std::move(element)), exact_elements, rectangular}};
    }

    /**
     * @brief Creates a table type from a schema copy.
     * @param schema Contract for the table; top-level fields/callbacks are copied.
     * @return A Type owning the copy through shared storage. Deeper schema pointers
     *         remain shared. Schema consistency is checked when the type is used.
     */
    static Type table(const Schema& schema);

    /**
     * @brief References a table schema without owning its target.
     * @param reference Schema::self or Schema::ref(name). Arrays preserve self scope;
     *                  an explicit table establishes a new self scope.
     * The constrained overload keeps table({}) from selecting this marker.
     */
    template <typename Reference>
        requires std::same_as<Reference, RefType>
    static Type table(Reference reference)
    {
        return Type{std::move(reference)};
    }

    /**
     * @brief Creates a table type sharing an existing schema object.
     * @param schema Non-null schema pointer; changes through other owners are visible here.
     * @return A Type retaining shared ownership of schema.
     * @throws Error If schema is null.
     * Use the const Schema& overload to copy the immediate schema instead.
     */
    static Type table(std::shared_ptr<Schema> schema)
    {
        if (!schema)
            throw Error("A table schema cannot be null");
        return Type{TableType{std::move(schema)}};
    }

    /**
     * @brief Builds a tagged descriptor from already-prepared alternative schemas.
     * @param discriminator Nonempty string key used to select the alternative.
     * @param alternatives Nonempty tag-to-schema map with nonempty tags and non-null pointers.
     *                     Each alternative must be field-based and declare a required string
     *                     discriminator constrained to its tag; validate() checks these rules.
     * @return A Type retaining the supplied schemas through shared ownership.
     * @throws Error If discriminator, alternatives, or a tag is empty, or a schema pointer is null.
     * This low-level factory does not insert discriminator fields. Prefer
     * Schema::Tagged or Field::Tagged to assemble payload-only alternatives.
     */
    static Type tagged(std::string discriminator,
                       std::unordered_map<std::string, std::shared_ptr<Schema>> alternatives)
    {
        if (discriminator.empty())
            throw Error("A tagged table discriminator cannot be empty");
        if (alternatives.empty())
            throw Error("A tagged table needs at least one alternative");
        for (const auto& [tag, schema] : alternatives)
        {
            // Keep low-level tag names consistent with Schema::Tagged's nonempty-tag contract.
            if (tag.empty())
                throw Error("A tagged table alternative cannot have an empty tag");
            if (!schema)
                throw Error("Tagged alternative '" + tag + "' needs a non-null schema");
        }
        return Type{TaggedTableType{std::move(discriminator), std::move(alternatives)}};
    }

   private:
    friend struct detail::SchemaCopier;

    std::variant<SingleType, ScalarType, AnyType, ArrayType, TableType, TaggedTableType, RefType>
        value_;

    explicit Type(SingleType value) : value_(std::move(value)) {}
    explicit Type(ScalarType value) : value_(value) {}
    explicit Type(AnyType value) : value_(value) {}
    explicit Type(ArrayType value) : value_(std::move(value)) {}
    explicit Type(TableType value) : value_(std::move(value)) {}
    explicit Type(TaggedTableType value) : value_(std::move(value)) {}
    explicit Type(RefType value) : value_(std::move(value)) {}
};

// We forward declare Value
// since Value can contain containers, which themselves need to refer
// to Value
struct Value;

/** @brief Explicit absence marker stored inside a Value. */
struct Null
{
    friend constexpr bool operator==(Null, Null) = default;
};

namespace detail
{
template <typename>
inline constexpr bool always_false_v = false;

template <typename T>
struct OptionalTraits
{
    static constexpr bool value = false;
};

template <typename T>
struct OptionalTraits<std::optional<T>>
{
    static constexpr bool value = true;
};
}  // namespace detail

/// @brief Owning scalar storage; integers, floating-point, boolean, and string remain distinct.
using Scalar = std::variant<double, std::int64_t, bool, std::string>;
/// @brief Owning sequence of values, used for raw arrays and nested arrays.
using ArrayValue = std::vector<Value>;
/// @brief Owning unordered mapping of literal string keys to raw values.
using TableValue = std::unordered_map<std::string, Value>;

// Since `Value` is an incomplete type at this point, we use pointers
using ArrayValuePtr = std::shared_ptr<ArrayValue>;
using TableValuePtr = std::shared_ptr<TableValue>;

/**
 * @brief Owning format-independent null, scalar, array, or table without an attached schema.
 * Copies duplicate nested storage; changing a copied Value does not change the source.
 * Use to_value()/make_table_value()/make_array() for construction and ValueView for
 * checked application conversion. holds<T>() and get<T>() expose raw storage categories.
 * Raw containers must form an acyclic ownership tree. append() and insert_or_assign()
 * check insertion ownership; direct raw-container edits must preserve this invariant.
 */
struct Value
{
    /** @brief Creates a scalar Value holding the default double value, 0.0. */
    Value() = default;
    /** @brief Deep-copies raw storage. @param other Source value, unchanged by the copy. */
    Value(const Value& other) : value_(clone_storage(other)) {}
    /// @brief Transfers storage and leaves the source holding Null.
    Value(Value&& other) noexcept : value_(std::move(other.value_))
    {
        // Moving a container leaves a null shared_ptr inside the variant; expose Null instead
        // so querying or copying the moved-from Value cannot dereference that pointer.
        other.value_ = Null{};
    }
    /**
     * @brief Replaces this value with an independent copy of another value tree.
     * @param other Source to copy; self-assignment is allowed.
     * @return This Value. References/views into replaced storage must no longer be used.
     */
    Value& operator=(const Value& other)
    {
        if (this != &other)
            value_ = clone_storage(other);
        return *this;
    }
    /**
     * @brief Transfers storage and leaves the source holding Null.
     * Invalidates views into the destination's replaced storage. Moving a descendant
     * into its parent is supported; moving an ancestor into its descendant throws Error
     * before changing either value, because it would create an owning cycle.
     */
    Value& operator=(Value&& other)
    {
        if (this != &other)
        {
            // Check before transferring ownership so a rejected ancestor move changes neither
            // value.
            if (other.contains_address(this))
                throw Error(
                    "Cannot move a Value into its own descendant: this would create an "
                    "owning cycle");
            // The source may be a descendant owned by this value. Take its storage
            // before releasing the parent container that holds the source object.
            auto storage = std::move(other.value_);
            // Preserve the same usable moved-from state as the move constructor.
            other.value_ = Null{};
            value_ = std::move(storage);
        }
        return *this;
    }

    /** @brief Takes scalar storage by value. @param single Scalar to copy/move into this Value. */
    Value(Scalar single) : value_(std::move(single)) {}

    /** @brief Stores an explicit null value. */
    Value(Null) : value_(Null{}) {}

    /** @brief Takes ownership of an array. @param array Elements copied/moved into this Value. */
    Value(ArrayValue array) : value_(std::make_shared<ArrayValue>(std::move(array))) {}

    /** @brief Takes ownership of a table. @param table Entries copied/moved into this Value. */
    Value(TableValue table) : value_(std::make_shared<TableValue>(std::move(table))) {}

    /**
     * @brief Tests the stored value category without converting its contents.
     * @tparam T Null, Scalar, ArrayValue, or TableValue; use Scalar for all primitive values.
     * @return True if the requested category is active. Inspect a Scalar separately
     *         to distinguish int64_t from double, bool, or std::string.
     */
    template <typename T>
    bool holds() const
    {
        // We handle the correspondence between value containers and their pointers internally,
        // so callers can use ArrayValue and TableValue directly.
        if constexpr (std::is_same_v<T, ArrayValue>)
        {
            return std::holds_alternative<ArrayValuePtr>(value_);
        }
        else if constexpr (std::is_same_v<T, TableValue>)
        {
            return std::holds_alternative<TableValuePtr>(value_);
        }
        else
        {
            // Pointer wrappers are private ownership details, not public storage categories.
            constexpr bool valid = std::is_same_v<T, Null> || std::is_same_v<T, Scalar>;
            static_assert(valid,
                          "tiny_schema: Value::holds<T>() requires a storage category (Null, "
                          "Scalar, ArrayValue or TableValue); use Scalar for primitive values");
            if constexpr (valid)
                return std::holds_alternative<T>(value_);
            else
                return false;
        }
    }

    /**
     * @brief Borrows raw storage in the requested category.
     * @tparam T Null, Scalar, ArrayValue, or TableValue; no application conversion is performed.
     * @return A const reference valid while this Value's storage remains unchanged.
     * @throws std::bad_variant_access On a category mismatch; use ValueView::as<T>()
     *                                for application conversion with path-aware Error messages.
     */
    template <typename T>
    const T& get() const
    {
        // Again, we handle the correspondence between value containers and their pointers
        // internally, so callers can use ArrayValue and TableValue directly.
        if constexpr (std::is_same_v<T, ArrayValue>)
        {
            return *std::get<ArrayValuePtr>(value_);
        }
        else if constexpr (std::is_same_v<T, TableValue>)
        {
            return *std::get<TableValuePtr>(value_);
        }
        else
        {
            // A const shared_ptr still permits mutation of its pointee; never expose it here.
            constexpr bool valid = std::is_same_v<T, Null> || std::is_same_v<T, Scalar>;
            static_assert(valid,
                          "tiny_schema: Value::get<T>() requires a storage category (Null, Scalar, "
                          "ArrayValue or TableValue); use ValueView::as<T>() for conversion");
            if constexpr (valid)
                return std::get<T>(value_);
            else
                throw Error("Invalid value storage category");
        }
    }

    /**
     * @brief Borrows mutable raw storage without applying schema checks.
     * @tparam T Null, Scalar, ArrayValue, or TableValue.
     * @return A mutable reference; changes can invalidate views/iterators into this tree.
     * @throws std::bad_variant_access If the stored category is not T.
     * Copies of this Value have independent storage and are not changed by the mutation.
     * @pre Raw edits must preserve acyclic ownership. Do not move a Value or its backing
     *      container into its own subtree, including through container insertion or swaps.
     * Standard container operations bypass Value's ownership checks. Prefer append() or
     * insert_or_assign() for checked insertion; these do not apply schema validation either.
     */
    template <typename T>
    T& get()
    {
        if constexpr (std::is_same_v<T, ArrayValue>)
        {
            return *std::get<ArrayValuePtr>(value_);
        }
        else if constexpr (std::is_same_v<T, TableValue>)
        {
            return *std::get<TableValuePtr>(value_);
        }
        else
        {
            // Hide owning pointers on mutable values too, so callers cannot create aliases.
            constexpr bool valid = std::is_same_v<T, Null> || std::is_same_v<T, Scalar>;
            static_assert(valid,
                          "tiny_schema: Value::get<T>() requires a storage category (Null, Scalar, "
                          "ArrayValue or TableValue); use ValueView::as<T>() for conversion");
            if constexpr (valid)
                return std::get<T>(value_);
            else
                throw Error("Invalid value storage category");
        }
    }

    /**
     * @brief Appends an independent copy to an array Value without applying a schema.
     * @param value Source to copy; may be this Value or one of its ancestors/descendants.
     * @throws Error If this Value does not contain an array; source and destination are unchanged.
     * Array growth can invalidate borrowed views and references, as with std::vector.
     */
    void append(const Value& value)
    {
        if (!holds<ArrayValue>())
            throw Error("Value::append() requires an array destination");
        // Snapshot aliases before growth: copying an ancestor must not observe its new child.
        Value copy(value);
        get<ArrayValue>().push_back(std::move(copy));
    }

    /**
     * @brief Appends a moved value to an array, rejecting owning cycles before mutation.
     * @param value Source to move; normally becomes Null on success.
     * @throws Error If the destination is not an array or belongs to the source's subtree.
     * An Error from these checks leaves both values unchanged. Allocation failures may
     * consume the source. Array growth invalidates references as with std::vector.
     */
    void append(Value&& value)
    {
        if (!holds<ArrayValue>())
            throw Error("Value::append() requires an array destination");
        // Accept by reference so the owner is still intact when checking the insertion target.
        // A move constructor alone cannot see a vector element that has not been published yet.
        if (value.contains_address(this))
            throw Error(
                "Cannot append a Value to itself or its own descendant: this would "
                "create an owning cycle; pass an lvalue to insert an independent copy");
        // The source may be an existing array element; detach it before reallocation invalidates
        // it.
        Value moved(std::move(value));
        get<ArrayValue>().push_back(std::move(moved));
    }

    /**
     * @brief Inserts or replaces a literal table key with an independent copy, without a schema.
     * @param name Key to insert or replace; dots have no special meaning.
     * @param value Source to copy; may alias this table or any of its entries.
     * @throws Error If this Value does not contain a table; source and destination are unchanged.
     * Replacing an entry invalidates views into its old storage; insertion may rehash the table.
     */
    void insert_or_assign(std::string name, const Value& value)
    {
        if (!holds<TableValue>())
            throw Error("Value::insert_or_assign() requires a table destination");
        // Copy before touching the map so an ancestor snapshot cannot include its own insertion.
        Value copy(value);
        get<TableValue>().insert_or_assign(std::move(name), std::move(copy));
    }

    /**
     * @brief Inserts or replaces a literal table key by moving, rejecting owning cycles.
     * @param name Key to insert or replace; dots have no special meaning.
     * @param value Source to move; becomes Null unless it is the entry being replaced.
     * @throws Error If the destination is not a table or belongs to the source's subtree.
     * An Error from these checks leaves both values unchanged. Allocation failures may
     * consume the source. No schema is applied; replacement invalidates old entry views.
     */
    void insert_or_assign(std::string name, Value&& value)
    {
        if (!holds<TableValue>())
            throw Error("Value::insert_or_assign() requires a table destination");
        // Checking the table owner also catches new-key insertion, before a mapped Value exists.
        if (value.contains_address(this))
            throw Error(
                "Cannot insert a Value into itself or its own descendant: this would "
                "create an owning cycle; pass an lvalue to insert an independent copy");
        // Detach first because replacing an ancestor entry may destroy the source Value object.
        Value moved(std::move(value));
        get<TableValue>().insert_or_assign(std::move(name), std::move(moved));
    }

    /**
     * @brief Visits the logical storage categories without exposing owning pointers.
     * @tparam Visitor Callable handling const Scalar&, const Null&, const ArrayValue&, and
     *                 const TableValue& with the same result type.
     * @param visitor Called once with a const reference to the active category.
     * @return The visitor's result, preserving references; visitor exceptions propagate.
     * Returned references borrow this Value's storage and must not outlive it.
     */
    template <typename Visitor>
    decltype(auto) visit(Visitor&& visitor) const
    {
        // Check the public, const-qualified categories before instantiating variant dispatch.
        // Exposing const shared_ptr<T>& here would still allow edits to validated Config data.
        constexpr bool callable = std::is_invocable_v<Visitor, const Scalar&> &&
                                  std::is_invocable_v<Visitor, const Null&> &&
                                  std::is_invocable_v<Visitor, const ArrayValue&> &&
                                  std::is_invocable_v<Visitor, const TableValue&>;
        static_assert(callable,
                      "tiny_schema: Value::visit() requires a visitor accepting const Scalar&, "
                      "const Null&, const ArrayValue& and const TableValue&; owning pointers "
                      "are not exposed");
        if constexpr (callable)
        {
            using Result = std::invoke_result_t<Visitor, const Scalar&>;
            constexpr bool same_result =
                std::is_same_v<Result, std::invoke_result_t<Visitor, const Null&>> &&
                std::is_same_v<Result, std::invoke_result_t<Visitor, const ArrayValue&>> &&
                std::is_same_v<Result, std::invoke_result_t<Visitor, const TableValue&>>;
            static_assert(same_result,
                          "tiny_schema: Value::visit() requires the same return type and "
                          "reference category for every alternative");
            if constexpr (same_result)
                return std::visit(
                    [&](const auto& storage) -> Result
                    {
                        using Storage = std::remove_cvref_t<decltype(storage)>;
                        if constexpr (std::is_same_v<Storage, ArrayValuePtr> ||
                                      std::is_same_v<Storage, TableValuePtr>)
                            return std::invoke(std::forward<Visitor>(visitor),
                                               std::as_const(*storage));
                        else
                            return std::invoke(std::forward<Visitor>(visitor), storage);
                    },
                    value_);
        }
    }

   private:
    using storage_t = std::variant<Scalar, Null, ArrayValuePtr, TableValuePtr>;

    /** @internal @brief Recursively copies pointees so Value copies never alias mutable trees. */
    static storage_t clone_storage(const Value& source);

    /** @internal @brief Checks whether destination belongs to this value's owned subtree. */
    bool contains_address(const Value* destination) const
    {
        // If the destination already lives inside the source, assigning the source's owning
        // storage to it would make that storage own itself through a child Value.
        if (this == destination)
            return true;
        if (holds<ArrayValue>())
        {
            for (const auto& child : get<ArrayValue>())
                if (child.contains_address(destination))
                    return true;
        }
        else if (holds<TableValue>())
        {
            for (const auto& [key, child] : get<TableValue>())
                if (child.contains_address(destination))
                    return true;
        }
        return false;
    }

    storage_t value_;
};

inline Value::storage_t Value::clone_storage(const Value& source)
{
    // Cloning is the only visitor that needs the private ownership wrappers.
    return std::visit(
        [](const auto& value) -> storage_t
        {
            using T = std::decay_t<decltype(value)>;

            if constexpr (std::is_same_v<T, Scalar> || std::is_same_v<T, Null>)
            {
                return value;
            }
            else if constexpr (std::is_same_v<T, ArrayValuePtr>)
            {
                ArrayValue copy;
                copy.reserve(value->size());
                for (const auto& entry : *value) copy.push_back(entry);
                return std::make_shared<ArrayValue>(std::move(copy));
            }
            else
            {
                TableValue copy;
                copy.reserve(value->size());
                for (const auto& [key, entry] : *value) copy.emplace(key, entry);
                return std::make_shared<TableValue>(std::move(copy));
            }
        },
        source.value_);
}

struct Field;

namespace detail
{
/** @internal @brief Identifies the active scalar storage alternative. */
constexpr SingleParameterKind raw_single_to_kind(const Scalar& raw)
{
    return std::visit(
        [](const auto& x) -> SingleParameterKind
        {
            using T = std::decay_t<decltype(x)>;
            return KindOf_t<T>{};
        },
        raw);
}

/** @internal @brief Returns a scalar kind label for diagnostics. */
constexpr std::string_view single_kind_to_str(const SingleParameterKind& kind)
{
    return std::visit(
        [](const auto& x) -> std::string_view
        {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::same_as<T, FloatKind>)
                return "floating-point number";
            else if constexpr (std::same_as<T, IntKind>)
                return "integer";
            else if constexpr (std::same_as<T, BoolKind>)
                return "boolean";
            else
                return "string";
        },
        kind);
}

/** @internal @brief Compares scalar kind tags without converting values. */
constexpr bool is_same_kind(const SingleParameterKind& a, const SingleParameterKind& b)
{
    return a.index() == b.index();
}

// Map field builders need these declarations before Schema is complete.
inline std::shared_ptr<Schema> make_open_table_schema(const Type& value_type);
inline std::shared_ptr<Schema> make_open_table_schema(const Field& entry_field);

/** @internal @brief Returns the scalar declaration reached through arrays, or nullptr. */
inline const Type* scalar_leaf_type(const Type& type)
{
    const Type* current = &type;
    std::unordered_set<const Type*> active;
    while (current->holds<ArrayType>())
    {
        if (!active.insert(current).second)
            throw Error(
                "Array element types contain an owning pointer cycle; "
                "use Schema::self or Schema::ref() for recursive tables");
        current = current->get<ArrayType>().element_type.get();
        if (!current)
            throw Error("An array needs a non-null element type");
    }
    return current->holds<SingleType>() || current->holds<ScalarType>() ? current : nullptr;
}

/** @internal @brief Identifies scalar kinds that support numeric bounds. */
constexpr bool is_numeric_kind(const SingleParameterKind& kind)
{
    return std::holds_alternative<FloatKind>(kind) || std::holds_alternative<IntKind>(kind);
}

/** @internal @brief Applies the same kind matching to concrete and choice scalar types. */
inline bool accepts_scalar_kind(const Type& type, const SingleParameterKind& kind)
{
    return type.holds<SingleType>() ? is_same_kind(type.get<SingleType>().kind, kind)
                                    : type.get<ScalarType>().accepts(kind);
}

inline bool is_numeric_type(const Type& type)
{
    if (type.holds<SingleType>())
        return is_numeric_kind(type.get<SingleType>().kind);
    const auto& kinds = type.get<ScalarType>();
    return !kinds.accepts(BoolKind{}) && !kinds.accepts(StringKind{});
}

}  // namespace detail
}  // namespace tiny_schema
