// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once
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
class Error : public std::runtime_error
{
   public:
    using std::runtime_error::runtime_error;
};

namespace detail
{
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
//   double temperature = params.get_single<double>("temperature");
//
// Nested tables, arrays of tables, and string-keyed maps are built from the same primitives.

// tagged structs for 'kind -> types'
struct FloatKind
{
    using value_t = double;
    static constexpr std::string_view name = "Float";
};

struct IntKind
{
    using value_t = std::int64_t;
    static constexpr std::string_view name = "Int";
};

struct BoolKind
{
    using value_t = bool;
    static constexpr std::string_view name = "Bool";
};

struct StringKind
{
    using value_t = std::string;
    static constexpr std::string_view name = "String";
};

using SingleParameterKind = std::variant<FloatKind, IntKind, BoolKind, StringKind>;

// tagged structs for 'type -> kind'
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

struct Type;

struct SingleType
{
    SingleParameterKind kind;
};

struct ArrayType
{
    std::shared_ptr<Type> element_type;
    std::optional<std::size_t> exact_elements = std::nullopt;
    bool rectangular = false;
};

/** @brief An exact or dynamic tensor dimension. */
struct Extent
{
    struct DynamicTag
    {
    };

    inline static constexpr DynamicTag Dynamic{};

    std::optional<std::size_t> size;

    constexpr Extent(std::size_t extent) : size(extent) {}
    constexpr Extent(DynamicTag) : size(std::nullopt) {}
};

// We have to forward declare `Schema` here, because
// the `table` parameter type has an internal schema as well
// but, Schema itself needs to know Type, creating
// a circular dependency
// We break it with this forward declaration and by using pointers to `Schema`,
// whenever we need a `Schema` within a `Type`
struct Schema;

struct TaggedTableType
{
    std::string discriminator;
    std::unordered_map<std::string, std::shared_ptr<Schema>> alternatives;
};

struct TableType
{
    std::shared_ptr<Schema> schema;
};

struct Type
{
    // Type is the recursive schema-side type representation. It deliberately has no
    // public default constructor: every instance must describe a scalar, array, or table.
    template <typename T>
    bool holds() const
    {
        return std::holds_alternative<T>(value_);
    }

    template <typename T>
    const T& get() const
    {
        return std::get<T>(value_);
    }

    template <typename Visitor>
    decltype(auto) visit(Visitor&& visitor) const
    {
        return std::visit(std::forward<Visitor>(visitor), value_);
    }

    static Type single(SingleParameterKind kind)
    {
        return Type{SingleType{kind}};
    }

    static Type array(Type element, std::optional<std::size_t> exact_elements = std::nullopt,
                      bool rectangular = false)
    {
        return Type{
            ArrayType{std::make_shared<Type>(std::move(element)), exact_elements, rectangular}};
    }

    static Type table(const Schema& schema)
    {
        return Type{TableType{std::make_shared<Schema>(schema)}};
    }

    static Type table(std::shared_ptr<Schema> schema)
    {
        if (!schema)
            throw Error("A table schema cannot be null");
        return Type{TableType{std::move(schema)}};
    }

    // Build a table type whose schema is selected by a string discriminator in the table.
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

// These are the containers
using Scalar = std::variant<double, std::int64_t, bool, std::string>;
using ArrayValue = std::vector<Value>;
using TableValue = std::unordered_map<std::string, Value>;

// Since `Value` is an incomplete type at this point, we use pointers
using ArrayValuePtr = std::shared_ptr<ArrayValue>;
using TableValuePtr = std::shared_ptr<TableValue>;

struct Value
{
    // Raw values are parser output and do not carry schema information. Arrays and tables are
    // pointer-backed only to make the recursive variant possible; callers interact with their
    // value types through holds<T>() and get<T>().
    Value() = default;
    // The pointers are an implementation detail. Copying a Value must not make two values share
    // a mutable nested array or table.
    Value(const Value& other) : value_(clone_storage(other)) {}
    Value(Value&&) noexcept = default;
    Value& operator=(const Value& other)
    {
        if (this != &other)
            value_ = clone_storage(other);
        return *this;
    }
    Value& operator=(Value&&) noexcept = default;

    Value(Scalar single) : value_(std::move(single)) {}

    Value(ArrayValue array) : value_(std::make_shared<ArrayValue>(std::move(array))) {}

    Value(TableValue table) : value_(std::make_shared<TableValue>(std::move(table))) {}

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

    template <typename Visitor>
    decltype(auto) visit(Visitor&& visitor) const
    {
        return std::visit(std::forward<Visitor>(visitor), value_);
    }

   private:
    using storage_t = std::variant<Scalar, ArrayValuePtr, TableValuePtr>;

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

constexpr bool is_same_kind(const SingleParameterKind& a, const SingleParameterKind& b)
{
    return a.index() == b.index();
}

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

inline std::string raw_parameter_table_to_string(const TableValue& tbl)
{
    std::string result{};
    std::vector<std::string> keys;
    keys.reserve(tbl.size());
    for (const auto& [key, value] : tbl) keys.push_back(key);
    std::sort(keys.begin(), keys.end());

    for (const auto& key : keys)
    {
        result += key + ": " + raw_value_type_name(tbl.at(key)) + "\n";
    }
    return result;
}

inline std::shared_ptr<Schema> make_open_table_schema(
    const Type& value_type);  // we need this forward declaration to be able to
                              // create a map schema before knowing the full type
struct Field;
inline std::shared_ptr<Schema> make_open_table_schema(const Field& entry_field);

inline bool has_scalar_leaves_only(const Type& type)
{
    if (type.holds<SingleType>())
        return true;
    if (type.holds<ArrayType>())
        return has_scalar_leaves_only(*type.get<ArrayType>().element_type);
    return false;
}

inline std::optional<SingleParameterKind> scalar_leaf_kind(const Type& type)
{
    if (type.holds<SingleType>())
        return type.get<SingleType>().kind;
    if (type.holds<ArrayType>())
        return scalar_leaf_kind(*type.get<ArrayType>().element_type);
    return std::nullopt;
}

constexpr bool is_numeric_kind(const SingleParameterKind& kind)
{
    return std::holds_alternative<FloatKind>(kind) || std::holds_alternative<IntKind>(kind);
}

inline std::string scalar_to_string(const Scalar& scalar);
inline std::string as_comma_separated_list(std::vector<std::string> values);
inline std::vector<std::string> sorted_names(const std::unordered_set<std::string>& names);
inline std::vector<std::string> sorted_names(
    const std::unordered_map<std::string, std::shared_ptr<Schema>>& values);

// Describes one named entry in a table schema. Use Float/Int/Bool/String for primitive entries,
// Table for a fixed set of nested keys, Map for arbitrary string keys with one shared value type,
// and Array (or the fluent array()) for repeated values. Fluent modifiers add defaults and
// constraints; parameters without defaults are required unless marked optional.

}  // namespace tiny_schema
