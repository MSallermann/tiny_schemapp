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
/** @internal @brief Appends nested exception messages with indentation. */
inline void append_formatted_error(std::string& output, const std::exception& error,
                                   std::size_t depth)
{
    if (depth != 0)
    {
        output.append(depth * 2, ' ');
        output += "caused by: ";
    }
    output += error.what();

    try
    {
        std::rethrow_if_nested(error);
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
/** @internal @brief Maps scalar storage types to their schema kind tags. */
template <typename T>
struct KindOf;

template <>
struct KindOf<double>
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

/**
 * @brief Recursive schema type: scalar, array, table, or tagged table.
 * Build with single(), array(), table(), or tagged(); there is no default type.
 * Copies share nested element/schema pointers. Use Field for names and constraints.
 */
struct Type
{
    /**
     * @brief Tests which descriptor is active without converting it.
     * @tparam T SingleType, ArrayType, TableType, or TaggedTableType.
     * @return True when T is the active descriptor; useful before get<T>().
     */
    template <typename T>
    bool holds() const
    {
        return std::holds_alternative<T>(value_);
    }

    /**
     * @brief Borrows the active descriptor for schema introspection.
     * @tparam T Descriptor type: SingleType, ArrayType, TableType, or TaggedTableType.
     * @return A reference tied to this Type's lifetime and current storage.
     * @throws std::bad_variant_access If this Type does not hold T.
     */
    template <typename T>
    const T& get() const
    {
        return std::get<T>(value_);
    }

    /**
     * @brief Dispatches a visitor to the active schema descriptor.
     * @tparam Visitor Callable handling const references to all four descriptor types.
     * @param visitor Invoked once; all alternatives must produce the same return type.
     * @return The visitor's result, preserving its value/reference category.
     * Visitor exceptions propagate. A returned reference may borrow this Type's storage.
     */
    template <typename Visitor>
    decltype(auto) visit(Visitor&& visitor) const
    {
        return std::visit(std::forward<Visitor>(visitor), value_);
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
    static Type table(const Schema& schema)
    {
        return Type{TableType{std::make_shared<Schema>(schema)}};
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
     * @param alternatives Nonempty tag-to-schema map; pointers must be non-null.
     *                     Each schema must already describe its discriminator entry.
     * @return A Type retaining the supplied schemas through shared ownership.
     * @throws Error If discriminator or alternatives is empty.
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
        return Type{TaggedTableType{std::move(discriminator), std::move(alternatives)}};
    }

   private:
    std::variant<SingleType, ArrayType, TableType, TaggedTableType> value_;

    explicit Type(SingleType value) : value_(std::move(value)) {}
    explicit Type(ArrayType value) : value_(std::move(value)) {}
    explicit Type(TableType value) : value_(std::move(value)) {}
    explicit Type(TaggedTableType value) : value_(std::move(value)) {}
};

// We forward declare Value
// since Value can contain containers, which themselves need to refer
// to Value
struct Value;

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
 * @brief Owning format-independent scalar, array, or table without an attached schema.
 * Copies duplicate nested storage; changing a copied Value does not change the source.
 * Use to_value()/make_table_value()/make_array() for construction and ValueView for
 * checked application conversion. holds<T>() and get<T>() expose raw storage categories.
 */
struct Value
{
    /** @brief Creates a scalar Value holding the default double value, 0.0. */
    Value() = default;
    /** @brief Deep-copies raw storage. @param other Source value, unchanged by the copy. */
    Value(const Value& other) : value_(clone_storage(other)) {}
    /// @brief Transfers storage; reassign a moved-from Value before inspecting its contents.
    Value(Value&&) noexcept = default;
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
    /// @brief Transfers storage; invalidates views into the destination's replaced storage.
    Value& operator=(Value&&) noexcept = default;

    /** @brief Takes scalar storage by value. @param single Scalar to copy/move into this Value. */
    Value(Scalar single) : value_(std::move(single)) {}

    /** @brief Takes ownership of an array. @param array Elements copied/moved into this Value. */
    Value(ArrayValue array) : value_(std::make_shared<ArrayValue>(std::move(array))) {}

    /** @brief Takes ownership of a table. @param table Entries copied/moved into this Value. */
    Value(TableValue table) : value_(std::make_shared<TableValue>(std::move(table))) {}

    /**
     * @brief Tests the stored value category without converting its contents.
     * @tparam T Scalar, ArrayValue, or TableValue; use Scalar for all primitive values.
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
            return std::holds_alternative<T>(value_);
        }
    }

    /**
     * @brief Borrows raw storage in the requested category.
     * @tparam T Scalar, ArrayValue, or TableValue; no application conversion is performed.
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
            return std::get<T>(value_);
        }
    }

    /**
     * @brief Borrows mutable raw storage without applying schema checks.
     * @tparam T Scalar, ArrayValue, or TableValue.
     * @return A mutable reference; changes can invalidate views/iterators into this tree.
     * @throws std::bad_variant_access If the stored category is not T.
     * Copies of this Value have independent storage and are not changed by the mutation.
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
            return std::get<T>(value_);
        }
    }

    /**
     * @brief Visits the underlying storage alternatives for low-level integrations.
     * @tparam Visitor Callable handling const Scalar&, const ArrayValuePtr&, and
     *                 const TableValuePtr& with the same result type.
     * @param visitor Called once with the active storage alternative.
     * @return The visitor's result, preserving references; visitor exceptions propagate.
     * Container alternatives are shared_ptr wrappers here. Prefer get<ArrayValue>()
     * or get<TableValue>() when a caller does not need to handle storage wrappers.
     */
    template <typename Visitor>
    decltype(auto) visit(Visitor&& visitor) const
    {
        return std::visit(std::forward<Visitor>(visitor), value_);
    }

   private:
    using storage_t = std::variant<Scalar, ArrayValuePtr, TableValuePtr>;

    /** @internal @brief Recursively copies pointees so Value copies never alias mutable trees. */
    static storage_t clone_storage(const Value& source);

    storage_t value_;
};

inline Value::storage_t Value::clone_storage(const Value& source)
{
    return source.visit(
        [](const auto& value) -> storage_t
        {
            using T = std::decay_t<decltype(value)>;

            if constexpr (std::is_same_v<T, Scalar>)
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
        });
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
            return T::name;
        },
        kind);
}

/** @internal @brief Compares scalar kind tags without converting values. */
constexpr bool is_same_kind(const SingleParameterKind& a, const SingleParameterKind& b)
{
    return a.index() == b.index();
}

/** @internal @brief Formats a schema type and its nested array shape. */
inline std::string parameter_type_name(const Type& type)
{
    return type.visit(
        [](const auto& t) -> std::string
        {
            using T = std::decay_t<decltype(t)>;

            if constexpr (std::is_same_v<T, SingleType>)
            {
                return std::string{single_kind_to_str(t.kind)};
            }
            else if constexpr (std::is_same_v<T, ArrayType>)
            {
                std::string result = "array<" + parameter_type_name(*t.element_type) + ">";
                if (t.exact_elements.has_value())
                    result += "[" + std::to_string(t.exact_elements.value()) + "]";
                return result;
            }
            else if constexpr (std::is_same_v<T, TableType>)
            {
                return "table";
            }
            else if constexpr (std::is_same_v<T, TaggedTableType>)
            {
                return "tagged table";
            }
        });
}

/** @internal @brief Formats the stored value category for type mismatch diagnostics. */
inline std::string raw_value_type_name(const Value& value)
{
    return value.visit(
        [](const auto& x) -> std::string
        {
            using T = std::decay_t<decltype(x)>;

            if constexpr (std::is_same_v<T, Scalar>)
            {
                return "single<" + std::string(single_kind_to_str(raw_single_to_kind(x))) + ">";
            }
            else if constexpr (std::is_same_v<T, ArrayValuePtr>)
            {
                return "array";
            }
            else if constexpr (std::is_same_v<T, TableValuePtr>)
            {
                return "table";
            }
        });
}

// Map field builders need these declarations before Schema is complete.
inline std::shared_ptr<Schema> make_open_table_schema(const Type& value_type);
inline std::shared_ptr<Schema> make_open_table_schema(const Field& entry_field);

/** @internal @brief Returns the scalar kind reached through array elements, or no kind for tables.
 */
inline std::optional<SingleParameterKind> scalar_leaf_kind(const Type& type)
{
    if (type.holds<SingleType>())
        return type.get<SingleType>().kind;
    if (type.holds<ArrayType>())
        return scalar_leaf_kind(*type.get<ArrayType>().element_type);
    return std::nullopt;
}

/** @internal @brief Identifies scalar kinds that support numeric bounds. */
constexpr bool is_numeric_kind(const SingleParameterKind& kind)
{
    return std::holds_alternative<FloatKind>(kind) || std::holds_alternative<IntKind>(kind);
}

}  // namespace detail
}  // namespace tiny_schema
