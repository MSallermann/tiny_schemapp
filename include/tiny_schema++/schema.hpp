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
inline void append_formatted_error(std::string& output,
                                   const std::exception& error,
                                   std::size_t            depth)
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
    using value_t                          = double;
    static constexpr std::string_view name = "Float";
};

struct IntKind
{
    using value_t                          = std::int64_t;
    static constexpr std::string_view name = "Int";
};

struct BoolKind
{
    using value_t                          = bool;
    static constexpr std::string_view name = "Bool";
};

struct StringKind
{
    using value_t                          = std::string;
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

    static Type array(Type element,
                      std::optional<std::size_t> exact_elements = std::nullopt,
                      bool rectangular = false)
    {
        return Type{ArrayType{std::make_shared<Type>(std::move(element)),
                              exact_elements,
                              rectangular}};
    }

    static Type table(const Schema& schema)
    {
        return Type{TableType{std::make_shared<Schema>(schema)}};
    }

    static Type table(std::shared_ptr<Schema> schema)
    {
        if (!schema) throw Error("A table schema cannot be null");
        return Type{TableType{std::move(schema)}};
    }

    // Build a table type whose schema is selected by a string discriminator in the table.
    static Type tagged(std::string discriminator,
                       std::unordered_map<std::string, std::shared_ptr<Schema>> alternatives)
    {
        if (discriminator.empty()) throw Error("A tagged table discriminator cannot be empty");
        if (alternatives.empty()) throw Error("A tagged table needs at least one alternative");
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
using ArrayValue  = std::vector<Value>;
using TableValue  = std::unordered_map<std::string, Value>;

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
        if (this != &other) value_ = clone_storage(other);
        return *this;
    }
    Value& operator=(Value&&) noexcept = default;

    Value(Scalar single) : value_(std::move(single)) {}

    Value(ArrayValue array)
        : value_(std::make_shared<ArrayValue>(std::move(array)))
    {
    }

    Value(TableValue table)
        : value_(std::make_shared<TableValue>(std::move(table)))
    {
    }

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
    return source.visit([](const auto& value) -> storage_t {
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

inline SingleParameterKind raw_single_to_kind(const Scalar& raw)
{
    return std::visit(
        [](const auto& x) -> SingleParameterKind {
            using T = std::decay_t<decltype(x)>;
            return KindOf_t<T>{};
        },
        raw);
}

inline std::string_view single_kind_to_str(const SingleParameterKind& kind)
{
    return std::visit(
        [](const auto& x) -> std::string_view {
            using T = std::decay_t<decltype(x)>;
            return T::name;
        },
        kind);
}

inline bool is_same_kind(const SingleParameterKind& a, const SingleParameterKind& b)
{
    return a.index() == b.index();
}

inline std::string parameter_type_name(const Type& type)
{
    return type.visit([](const auto& t) -> std::string {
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
    return value.visit([](const auto& x) -> std::string {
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
    const Type& value_type);  // we need this forward declaration to be able to create
                                       // a map schema before knowing the full type
struct Field;
inline std::shared_ptr<Schema> make_open_table_schema(const Field& entry_field);

inline bool has_scalar_leaves_only(const Type& type)
{
    if (type.holds<SingleType>()) return true;
    if (type.holds<ArrayType>()) return has_scalar_leaves_only(*type.get<ArrayType>().element_type);
    return false;
}

inline std::optional<SingleParameterKind> scalar_leaf_kind(const Type& type)
{
    if (type.holds<SingleType>()) return type.get<SingleType>().kind;
    if (type.holds<ArrayType>())
        return scalar_leaf_kind(*type.get<ArrayType>().element_type);
    return std::nullopt;
}

inline bool is_numeric_kind(const SingleParameterKind& kind)
{
    return std::holds_alternative<FloatKind>(kind) ||
           std::holds_alternative<IntKind>(kind);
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
struct Field
{
    std::string                                    m_name;
    Type                                  m_type;
    // Used by the constrained Array overload; the unnamed field describes each element.
    std::shared_ptr<Field>              m_array_element_field;
    bool                                      m_unnamed = false;
    bool                                      m_optional = false;
    std::optional<std::string>                     m_label          = std::nullopt;
    std::optional<Value>               m_default_value  = std::nullopt;
    std::optional<Scalar>              m_min            = std::nullopt;
    std::optional<Scalar>              m_max            = std::nullopt;
    bool                                          m_min_exclusive  = false;
    bool                                          m_max_exclusive  = false;
    std::optional<int>                             m_min_elements   = std::nullopt;
    std::optional<int>                             m_max_elements   = std::nullopt;
    std::optional<std::vector<Scalar>> m_allowed_values = std::nullopt;

    Field(std::string name, Type type)
        : m_name(std::move(name)), m_type(std::move(type))
    {
    }

    Field(std::nullptr_t, Type type)
        : m_type(std::move(type)), m_unnamed(true)
    {
    }

    static Field Table(const std::string& name, const Schema& schema)
    {
        return Field{name, Type::table(schema)};
    }

    static Field Map(const std::string& name, const Type& value_type)
    {
        return Field{name, Type::table(make_open_table_schema(value_type))};
    }

    static Field Map(const std::string& name, const Field& entry_field);

    static Field Map(const std::string& name, const Schema& schema)
    {
        return Field{
            name, Type::table(make_open_table_schema(Type::table(schema)))};
    }

    static Field Array(const std::string& name, const Type& parameter_type)
    {
        return Field{name, Type::array(parameter_type)};
    }

    static Field Array(const std::string& name, const Field& element_field);

    static Field Array(const std::string& name, const Schema& schema)
    {
        return Field{name, Type::array(Type::table(schema))};
    }

    static Field Single(const std::string& name, const SingleParameterKind& kind)
    {
        return Field{name, Type::single(kind)};
    }

    static Field Single(std::nullptr_t, const SingleParameterKind& kind)
    {
        return Field{nullptr, Type::single(kind)};
    }

    inline static auto Float(const std::string& name)
    {
        return Field::Single(name, FloatKind{});
    }

    inline static auto Float(std::nullptr_t)
    {
        return Field::Single(nullptr, FloatKind{});
    }

    inline static auto Int(const std::string& name)
    {
        return Field::Single(name, IntKind{});
    }

    inline static auto Int(std::nullptr_t)
    {
        return Field::Single(nullptr, IntKind{});
    }

    inline static auto Bool(const std::string& name)
    {
        return Field::Single(name, BoolKind{});
    }

    inline static auto Bool(std::nullptr_t)
    {
        return Field::Single(nullptr, BoolKind{});
    }

    inline static auto String(const std::string& name)
    {
        return Field::Single(name, StringKind{});
    }

    inline static auto String(std::nullptr_t)
    {
        return Field::Single(nullptr, StringKind{});
    }

    Field& optional()
    {
        m_optional = true;
        return *this;
    }

    Field& label(std::optional<std::string> label)
    {
        this->m_label = std::move(label);
        return *this;
    }

    Field& array(std::optional<std::size_t> exact_elements = std::nullopt,
                 bool rectangular = false)
    {
        m_type = Type::array(m_type, exact_elements, rectangular);
        return *this;
    }

    /** @brief Convert a scalar field into a rectangular tensor field. */
    Field& tensor(std::initializer_list<Extent> extents)
    {
        return tensor(std::vector<Extent>{extents});
    }

    Field& tensor(const std::vector<std::size_t>& extents)
    {
        std::vector<Extent> tensor_extents;
        tensor_extents.reserve(extents.size());
        for (const auto extent : extents) tensor_extents.emplace_back(extent);
        return tensor(tensor_extents);
    }

    Field& tensor(const std::vector<Extent>& extents)
    {
        if (extents.empty()) throw Error("A tensor field needs at least one extent");
        if (!m_type.holds<SingleType>())
            throw Error("The fluent `tensor` modifier can only be used on a scalar field");

        std::vector<Extent> reversed(extents);
        std::reverse(reversed.begin(), reversed.end());
        for (const auto& extent : reversed) array(extent.size, true);
        return *this;
    }

    /** @brief Describe a rectangular nested scalar array with exact or dynamic extents. */
    static Field Tensor(const std::string& name,
                        std::initializer_list<Extent> extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        return Tensor(name, std::vector<Extent>{extents}, kind);
    }

    static Field Tensor(const std::string& name,
                        const std::vector<std::size_t>& extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        std::vector<Extent> tensor_extents;
        tensor_extents.reserve(extents.size());
        for (const auto extent : extents) tensor_extents.emplace_back(extent);
        return Tensor(name, tensor_extents, kind);
    }

    static Field Tensor(const std::string& name,
                        const std::vector<Extent>& extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        Field field = Field::Single(name, kind);
        field.tensor(extents);
        return field;
    }

    /**
     * @brief Describe a table selected by a string discriminator.
     * @details The supplied schemas describe payload fields. The discriminator field is inserted
     * automatically and constrained to the corresponding alternative name.
     */
    static Field Tagged(const std::string& name,
                        const std::string& discriminator,
                        const std::unordered_map<std::string, Schema>& alternatives);

    Field& default_empty()
    {
        if (!m_type.holds<ArrayType>())
        {
            throw Error("Tried to use `default_empty` on a non ArrayType");
        }
        m_default_value = ArrayValue{};
        return *this;
    }

    Field& default_value(const Scalar& value)
    {
        m_default_value = Value{value};
        return *this;
    }

    Field& default_value(const Value& default_value)
    {
        m_default_value = default_value;
        return *this;
    }

    Field& default_value(std::optional<Value> default_value)
    {
        m_default_value = std::move(default_value);
        return *this;
    }

    Field& min(std::optional<Scalar> min)
    {
        if (min.has_value() && !has_scalar_leaves_only(m_type))
            throw Error("`min` is not valid for table-valued parameter '" + m_name +
                                        "'");
        this->m_min = std::move(min);
        m_min_exclusive = false;
        return *this;
    }

    Field& max(std::optional<Scalar> max)
    {
        if (max.has_value() && !has_scalar_leaves_only(m_type))
            throw Error("`max` is not valid for table-valued parameter '" + m_name +
                                        "'");
        this->m_max = std::move(max);
        m_max_exclusive = false;
        return *this;
    }

    Field& greater_than(std::optional<Scalar> bound)
    {
        min(std::move(bound));
        m_min_exclusive = true;
        return *this;
    }

    Field& less_than(std::optional<Scalar> bound)
    {
        max(std::move(bound));
        m_max_exclusive = true;
        return *this;
    }

    Field& min_elements(std::optional<int> min_elements)
    {
        if (min_elements.has_value() && !m_type.holds<ArrayType>())
            throw Error("`min_elements` is only valid for array parameter '" +
                                        m_name + "'");
        this->m_min_elements = min_elements;
        return *this;
    }

    Field& max_elements(std::optional<int> max_elements)
    {
        if (max_elements.has_value() && !m_type.holds<ArrayType>())
            throw Error("`max_elements` is only valid for array parameter '" +
                                        m_name + "'");
        this->m_max_elements = max_elements;
        return *this;
    }

    Field& allowed_values(std::initializer_list<Scalar> values)
    {
        if (!has_scalar_leaves_only(m_type))
            throw Error(
                "`allowed_values` is not valid for table-valued parameter '" + m_name + "'");
        this->m_allowed_values = std::vector<Scalar>{values};
        return *this;
    }

};

inline Field Field::Array(const std::string& name, const Field& element_field)
{
    if (!element_field.m_unnamed)
        throw Error("An array element field must be created with nullptr as its name");
    if (element_field.m_default_value.has_value() || element_field.m_optional)
        throw Error("An unnamed field cannot have a default or be optional");
    if (!has_scalar_leaves_only(element_field.m_type))
        throw Error("A constrained array element must contain scalar values or arrays");

    Field result{name, Type::array(element_field.m_type)};
    result.m_array_element_field = std::make_shared<Field>(element_field);
    return result;
}

template <typename T>
T get_single_as(const Scalar& value, std::string_view name)
{
    if constexpr (std::is_floating_point_v<T> && !std::is_same_v<T, double>)
    {
        const double source = get_single_as<double>(value, name);
        if (source < std::numeric_limits<T>::lowest() || source > std::numeric_limits<T>::max())
        {
            throw Error("Value for '" + std::string{name} +
                                     "' is outside the range of the requested floating-point type.");
        }
        return static_cast<T>(source);
    }
    else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, std::int64_t> &&
                       !std::is_same_v<T, bool>)
    {
        const auto source = get_single_as<std::int64_t>(value, name);
        if (!std::in_range<T>(source))
        {
            throw Error("Value for '" + std::string{name} +
                                     "' is outside the range of the requested integral type.");
        }
        return static_cast<T>(source);
    }
    else if constexpr (std::is_same_v<T, const char*>)
    {
        static_assert(!std::is_same_v<T, const char*>, "Use std::string, not const char*");
    }
    else if (std::holds_alternative<T>(value))
    {
        return std::get<T>(value);
    }

    throw Error("Tried to use '" + std::string{name} +
                             "' as an incompatible scalar type.");
}

template <typename T>
T get_single(const Value& value, std::string_view name)
{
    if (!value.holds<Scalar>())
    {
        throw Error("Tried to use '" + std::string{name} +
                                 "' as a scalar, but it is not scalar.");
    }

    return get_single_as<T>(value.get<Scalar>(), name);
}

template <typename T>
std::vector<T> get_array(const Value& value, std::string_view name)
{
    if (!value.holds<ArrayValue>())
    {
        throw Error("Tried to use '" + std::string{name} +
                                 "' as an array, but it is not an array.");
    }

    const auto& arr = value.get<ArrayValue>();

    std::vector<T> out;
    out.reserve(arr.size());

    for (std::size_t i = 0; i < arr.size(); ++i)
    {
        out.push_back(get_single<T>(arr[i], std::string{name} + "[" + std::to_string(i) + "]"));
    }

    return out;
}

template <typename T>
void append_flat_array(const Value& value, std::string_view path, std::vector<T>& output)
{
    if (value.holds<ArrayValue>())
    {
        const auto& entries = value.get<ArrayValue>();
        for (std::size_t i = 0; i < entries.size(); ++i)
            append_flat_array(entries[i],
                              std::string{path} + "[" + std::to_string(i) + "]",
                              output);
        return;
    }

    output.push_back(get_single<T>(value, path));
}

/** @brief Read an array whose entries are scalar arrays. */
template <typename T>
std::vector<std::vector<T>> get_nested_array(const Value& value, std::string_view name)
{
    if (!value.holds<ArrayValue>())
        throw Error("Expected an array at '" + std::string{name} + "'");

    const auto& outer = value.get<ArrayValue>();
    std::vector<std::vector<T>> result;
    result.reserve(outer.size());
    for (std::size_t index = 0; index < outer.size(); ++index)
    {
        const auto row_name =
            std::string{name} + "[" + std::to_string(index) + "]";
        result.push_back(get_array<T>(outer[index], row_name));
    }
    return result;
}

/** @brief Flatten a validated nested scalar array in row-major order. */
// Fixed extents should normally be declared with Field::Tensor so shape validation remains part
// of the schema.
template <typename T>
std::vector<T> get_flat_array(const Value& value, std::string_view name)
{
    std::vector<T> output;
    append_flat_array(value, name, output);
    return output;
}

/** @brief Owning, row-major access to a rectangular nested scalar array. */
template <typename T, std::size_t Rank>
class Tensor
{
    static_assert(Rank > 0, "A tensor must have at least one dimension");

public:
    using shape_type = std::array<std::size_t, Rank>;

    Tensor(shape_type shape, std::vector<T> values)
        : shape_(std::move(shape)), values_(std::move(values))
    {
    }

    const shape_type& shape() const { return shape_; }

    const std::vector<T>& data() const { return values_; }

    template <typename... Indices>
        requires(sizeof...(Indices) == Rank &&
                 (std::is_integral_v<std::remove_cvref_t<Indices>> && ...))
    T operator()(Indices... indices) const
    {
        const std::array<std::size_t, Rank> coordinates{checked_index(indices)...};
        std::size_t offset = 0;
        for (std::size_t dimension = 0; dimension < Rank; ++dimension)
        {
            if (coordinates[dimension] >= shape_[dimension])
                throw Error("Tensor index is out of bounds");
            offset = offset * shape_[dimension] + coordinates[dimension];
        }
        return values_.at(offset);
    }

private:
    template <typename Index>
    static std::size_t checked_index(Index index)
    {
        if constexpr (std::is_signed_v<Index>)
        {
            if (index < 0) throw Error("Tensor indices cannot be negative");
        }
        return static_cast<std::size_t>(index);
    }

    shape_type shape_;
    std::vector<T> values_;
};

/** @brief Read a rectangular nested scalar array as an owning row-major tensor. */
template <typename T, std::size_t Rank>
Tensor<T, Rank> get_tensor(const Value& value, std::string_view name)
{
    static_assert(Rank > 0, "A tensor must have at least one dimension");

    using shape_type = typename Tensor<T, Rank>::shape_type;
    std::array<std::optional<std::size_t>, Rank> dimensions{};
    std::vector<T> data;

    auto visit = [&](const Value& current,
                     std::size_t depth,
                     const std::string& path,
                     auto&& self) -> void {
        if (depth == Rank)
        {
            if (current.holds<ArrayValue>())
                throw Error("Expected a scalar at '" + path + "'");
            data.push_back(get_single<T>(current, path));
            return;
        }

        if (!current.holds<ArrayValue>())
        {
            throw Error("Expected an array at '" + path + "' while reading a " +
                        std::to_string(Rank) + "D tensor");
        }

        const auto& entries = current.get<ArrayValue>();
        if (!dimensions[depth].has_value())
            dimensions[depth] = entries.size();
        else if (*dimensions[depth] != entries.size())
            throw Error("Tensor dimension " + std::to_string(depth) + " at '" + path +
                        "' is not rectangular");

        for (std::size_t index = 0; index < entries.size(); ++index)
        {
            self(entries[index],
                 depth + 1,
                 path + "[" + std::to_string(index) + "]",
                 self);
        }
    };

    visit(value, 0, std::string{name}, visit);

    shape_type shape{};
    for (std::size_t dimension = 0; dimension < Rank; ++dimension)
        shape[dimension] = dimensions[dimension].value_or(0);

    return Tensor<T, Rank>{shape, std::move(data)};
}

inline void validate_single_against_kind(const SingleParameterKind& expected,
                                         const Scalar&  scalar,
                                         std::string_view           path)
{
    auto actual = raw_single_to_kind(scalar);

    if (!is_same_kind(expected, actual))
    {
        throw Error("Validation error for '" + std::string{path} + "': expected " +
                                 std::string{single_kind_to_str(expected)} + ", got " +
                                 std::string{single_kind_to_str(actual)});
    }
}

inline void validate_value_against_type(const Type&     parameter_type,
                                        const Value& value,
                                        std::string_view         path)
{
    parameter_type.visit([&](const auto& t) {
        using T = std::decay_t<decltype(t)>;

        if constexpr (std::is_same_v<T, SingleType>)
        {
            if (!value.holds<Scalar>())
            {
                throw Error("Validation error for parameter " + std::string{path} +
                                         ": expected single, got " + raw_value_type_name(value));
            }

            validate_single_against_kind(t.kind, value.get<Scalar>(), path);
        }
        else if constexpr (std::is_same_v<T, ArrayType>)
        {
            if (!value.holds<ArrayValue>())
            {
                throw Error("Validation error for parameter " + std::string{path} +
                                         ": expected array, got " + raw_value_type_name(value));
            }

            const auto& arr = value.get<ArrayValue>();

            if (t.exact_elements.has_value() &&
                arr.size() != t.exact_elements.value())
            {
                throw Error("Validation error for '" + std::string{path} +
                            "': expected " + std::to_string(t.exact_elements.value()) +
                            " elements, got " + std::to_string(arr.size()));
            }

            if (t.rectangular && t.element_type->template holds<ArrayType>())
            {
                std::optional<std::size_t> expected_nested_elements;
                for (std::size_t i = 0; i < arr.size(); ++i)
                {
                    if (!arr[i].holds<ArrayValue>()) continue;

                    const auto nested_elements = arr[i].get<ArrayValue>().size();
                    if (!expected_nested_elements.has_value())
                        expected_nested_elements = nested_elements;
                    else if (*expected_nested_elements != nested_elements)
                    {
                        throw Error("Validation error for '" + std::string{path} +
                                    "': nested arrays are not rectangular");
                    }
                }
            }

            for (std::size_t i = 0; i < arr.size(); ++i)
            {
                validate_value_against_type(
                    *t.element_type, arr[i], std::string{path} + "[" + std::to_string(i) + "]");
            }
        }
        else if constexpr (std::is_same_v<T, TableType>)
        {
            if (!value.holds<TableValue>())
            {
                throw Error("Validation error for '" + std::string{path} +
                                         "': expected table, got " + raw_value_type_name(value));
            }
            // No further validation is needed here because it will be called in the recursive
            // `apply_schema` function
        }
        else if constexpr (std::is_same_v<T, TaggedTableType>)
        {
            if (!value.holds<TableValue>())
            {
                throw Error("Validation error for '" + std::string{path} +
                            "': expected table, got " + raw_value_type_name(value));
            }

            const auto& table = value.get<TableValue>();
            const auto  it    = table.find(t.discriminator);
            if (it == table.end() || !it->second.template holds<Scalar>() ||
                !std::holds_alternative<std::string>(it->second.template get<Scalar>()))
            {
                throw Error("Tagged table '" + std::string{path} +
                            "' needs a string discriminator '" + t.discriminator + "'");
            }

            const auto& tag = std::get<std::string>(it->second.template get<Scalar>());
            if (!t.alternatives.contains(tag))
            {
                throw Error("Unknown tag '" + tag + "' for tagged table '" +
                            std::string{path} + "'. Available tags: [" +
                            as_comma_separated_list(sorted_names(t.alternatives)) + "]");
            }
        }
    });
}

// Takes a Value and applies a function to each scalar leaf value
// NOTE: this will recurse into `Scalar` and arrays of `Scalar`, but *not*
// into the values of a `TableValue`
template <typename Func>
void for_each_scalar_leaf(const Value& value, std::string_view path, Func&& func)
{
    if (value.holds<Scalar>())
    {
        func(value.get<Scalar>(), path);
    }
    else if (value.holds<ArrayValue>())
    {
        const auto& arr = value.get<ArrayValue>();
        for (std::size_t i = 0; i < arr.size(); ++i)
        {
            for_each_scalar_leaf(arr[i], std::string{path} + "[" + std::to_string(i) + "]", func);
        }
    }
}

inline void validate_allowed_values(const Field& desc,
                                    const Value&   value,
                                    std::string_view           path)
{
    if (!desc.m_allowed_values.has_value()) return;

    for_each_scalar_leaf(value, path, [&](const Scalar& x, std::string_view leaf_path) {
        const bool ok =
            std::any_of(desc.m_allowed_values->begin(),
                        desc.m_allowed_values->end(),
                        [&](const Scalar& allowed) { return x == allowed; });

        if (!ok)
        {
            throw Error("Validation error for '" + std::string{leaf_path} +
                        "': expected one of [" +
                        [&]() {
                            std::vector<std::string> allowed;
                            allowed.reserve(desc.m_allowed_values->size());
                            for (const auto& entry : *desc.m_allowed_values)
                                allowed.push_back(scalar_to_string(entry));
                            return as_comma_separated_list(std::move(allowed));
                        }() +
                        "], got " + scalar_to_string(x));
        }
    });
}

inline void validate_finite(const Value& value, std::string_view path)
{
    for_each_scalar_leaf(
        value, path, [](const Scalar& scalar, std::string_view leaf_path) {
            const auto* x = std::get_if<double>(&scalar);
            if (x)
            {
                static_assert(std::numeric_limits<double>::is_iec559 &&
                              sizeof(double) == sizeof(std::uint64_t));
                constexpr std::uint64_t exponent_mask = UINT64_C(0x7ff0000000000000);
                const auto bits = std::bit_cast<std::uint64_t>(*x);

                // Inspect the exponent bits directly because this project is built with
                // -ffast-math, under which std::isfinite may be optimized to always return true.
                if ((bits & exponent_mask) == exponent_mask)
                {
                    throw Error("Validation error for '" + std::string{leaf_path} +
                                             "': floating-point value must be finite");
                }
            }
        });
}

inline void validate_min_value(const Field& desc,
                               const Value&   value,
                               std::string_view           path)
{
    if (!desc.m_min.has_value())
    {
        return;
    }

    const Scalar& min_raw = desc.m_min.value();

    for_each_scalar_leaf(
        value, path, [&](const Scalar& scalar, const std::string_view leaf_path) {
            std::visit(
                [&](const auto& x) {
                    using T = std::decay_t<decltype(x)>;

                    if constexpr (!std::is_same_v<T, double> && !std::is_same_v<T, std::int64_t>)
                    {
                        throw Error("Validation error for '" + std::string{leaf_path} +
                                                 "': min is only valid for numeric parameters");
                    }
                    else
                    {
                        const T min_ = get_single_as<T>(min_raw, std::string{path} + "_min");

                        if (desc.m_min_exclusive ? x <= min_ : x < min_)
                        {
                            throw Error(
                                "Validation error for '" + std::string{leaf_path} +
                                (desc.m_min_exclusive ? "': must be greater than " :
                                                        "': below minimum value of ") +
                                std::to_string(min_));
                        }
                    }
                },
                scalar);
        });
}

inline void validate_max_value(const Field& desc,
                               const Value&   value,
                               std::string_view           path)
{
    if (!desc.m_max.has_value())
    {
        return;
    }

    const Scalar& max_raw = desc.m_max.value();

    for_each_scalar_leaf(
        value, path, [&](const Scalar& scalar, const std::string_view leaf_path) {
            std::visit(
                [&](const auto& x) {
                    using T = std::decay_t<decltype(x)>;

                    if constexpr (std::is_same_v<T, double> || std::is_same_v<T, std::int64_t>)
                    {
                        const T max_ = get_single_as<T>(max_raw, std::string{path} + "_max");

                        if (desc.m_max_exclusive ? x >= max_ : x > max_)
                        {
                            throw Error(
                                "Validation error for parameter " + std::string{leaf_path} +
                                (desc.m_max_exclusive ? ": must be less than " :
                                                        ": above maximum value of ") +
                                std::to_string(max_));
                        }
                    }
                    else
                    {
                        throw Error("Validation error for parameter " +
                                                 std::string{leaf_path} +
                                                 ": max is only valid for numeric parameters");
                    }
                },
                scalar);
        });
}

inline void validate_min_elements(const Field& desc,
                                  const Value&   value,
                                  std::string_view           path)
{
    if (!desc.m_min_elements.has_value())
    {
        return;
    }

    if (!value.holds<ArrayValue>())
    {
        throw Error("Validation error for parameter " + std::string{path} +
                                 ": min_elements is only valid for arrays");
    }

    const auto size         = static_cast<int>(value.get<ArrayValue>().size());
    const auto min_elements = desc.m_min_elements.value();

    if (size < min_elements)
    {
        throw Error("Validation error for '" + std::string{path} +
                                 "': less than minimum number of elements, which is " +
                                 std::to_string(min_elements));
    }
}

inline void validate_max_elements(const Field& desc,
                                  const Value&   value,
                                  std::string_view           path)
{
    if (!desc.m_max_elements.has_value())
    {
        return;
    }

    if (!value.holds<ArrayValue>())
    {
        throw Error("Validation error for parameter " + std::string{path} +
                                 ": max_elements is only valid for arrays");
    }

    const auto size         = static_cast<int>(value.get<ArrayValue>().size());
    const auto max_elements = desc.m_max_elements.value();

    if (size > max_elements)
    {
        throw Error("Validation error for '" + std::string{path} +
                                 "': more than maximum number of elements, which is " +
                                 std::to_string(max_elements));
    }
}

inline void validate_value_against_field(const Field& desc,
                                              const Value&   value,
                                              std::string_view           path)
{
    validate_value_against_type(desc.m_type, value, path);
    if (desc.m_array_element_field)
    {
        const auto& elements = value.get<ArrayValue>();
        for (std::size_t i = 0; i < elements.size(); ++i)
        {
            validate_value_against_field(
                *desc.m_array_element_field,
                elements[i],
                std::string{path} + "[" + std::to_string(i) + "]");
        }
    }
    validate_finite(value, path);
    validate_min_elements(desc, value, path);
    validate_max_elements(desc, value, path);
    validate_allowed_values(desc, value, path);
    validate_min_value(desc, value, path);
    validate_max_value(desc, value, path);
}

struct Schema
{
    // Closed schemas reject keys not listed in fields. Map fields internally use an
    // open schema whose extra entry type/field validates every arbitrary key against the same
    // value specification.
    std::vector<Field> fields;

    bool                                  allow_extra_entries = false;
    std::optional<Type>                   extra_entry_type    = std::nullopt;
    std::optional<Field>                  extra_entry_field   = std::nullopt;
    // Validators see the normalized table, so defaults and nested validation are already done.
    std::vector<std::function<void(const TableValue&, std::string_view)>> validators;

    Schema() = default;
    Schema(std::initializer_list<Field> init) : fields(init) {}

    Schema& add_validator(
        std::function<void(const TableValue&, std::string_view)> validator)
    {
        if (!validator) throw Error("A schema validator cannot be empty");
        validators.push_back(std::move(validator));
        return *this;
    }

    void validate() const;

    std::unordered_set<std::string> known_names() const
    {
        std::unordered_set<std::string> known_names;

        for (const auto& desc : fields)
        {
            known_names.insert(desc.m_name);
        }
        return known_names;
    }
};

inline Field Field::Tagged(const std::string& name,
                           const std::string& discriminator,
                           const std::unordered_map<std::string, Schema>& alternatives)
{
    std::unordered_map<std::string, std::shared_ptr<Schema>> tagged_alternatives;
    tagged_alternatives.reserve(alternatives.size());

    for (const auto& [tag, payload] : alternatives)
    {
        if (tag.empty()) throw Error("A tagged table alternative cannot have an empty tag");
        if (payload.known_names().contains(discriminator))
            throw Error("Tagged table payload for '" + name + "' must not declare '" +
                        discriminator + "'");

        auto schema = std::make_shared<Schema>();
        schema->fields.emplace_back(
            Field::String(discriminator)
                .allowed_values({Scalar{tag}})
                .default_value(Scalar{tag}));
        schema->fields.insert(schema->fields.end(), payload.fields.begin(), payload.fields.end());
        schema->allow_extra_entries = payload.allow_extra_entries;
        schema->extra_entry_type    = payload.extra_entry_type;
        schema->extra_entry_field   = payload.extra_entry_field;
        schema->validators          = payload.validators;
        tagged_alternatives.emplace(tag, std::move(schema));
    }

    return Field{name, Type::tagged(discriminator, std::move(tagged_alternatives))};
}

inline Field Field::Map(const std::string& name, const Field& entry_field)
{
    if (!entry_field.m_unnamed)
        throw Error("A map entry field must be created with nullptr as its name");
    if (entry_field.m_default_value.has_value() || entry_field.m_optional)
        throw Error("An unnamed field cannot have a default or be optional");
    if (!has_scalar_leaves_only(entry_field.m_type))
        throw Error("A constrained map entry must contain scalar values or arrays");

    return Field{name, Type::table(make_open_table_schema(entry_field))};
}

// Convert ordinary C++ values into the format-independent representation used by the schema
// layer. Keeping this conversion here lets domain serializers build tables without repeating
// Scalar/ArrayValue plumbing for every field.
struct Config;

template <typename T>
concept ConvertibleToConfig = requires(const T& value)
{
    { value.to_config() } -> std::same_as<Config>;
};

inline Value to_value(const Value& value) { return value; }
inline Value to_value(const Scalar& value) { return Value{value}; }
inline Value to_value(const TableValue& values) { return Value{values}; }
inline Value to_value(const Config& value);
inline Value to_value(const char* value) { return Value{Scalar{std::string{value}}}; }
inline Value to_value(std::string_view value) { return Value{Scalar{std::string{value}}}; }
inline Value to_value(const std::string& value) { return Value{Scalar{value}}; }
inline Value to_value(bool value) { return Value{Scalar{value}}; }
inline Value to_value(double value) { return Value{Scalar{value}}; }
inline Value to_value(float value) { return Value{Scalar{static_cast<double>(value)}}; }

template <typename T>
    requires(std::is_integral_v<T> && !std::is_same_v<T, bool>)
Value to_value(T value)
{
    if (!std::in_range<std::int64_t>(value))
        throw Error("Integral value is outside tiny_schema's supported signed 64-bit range");
    return Value{Scalar{static_cast<std::int64_t>(value)}};
}

template <ConvertibleToConfig T>
Value to_value(const T& value)
{
    return to_value(value.to_config());
}

// Declare every container overload before defining them so recursive conversion works for
// mixed nesting too, such as a vector of maps or an array of vectors.
template <typename T>
Value to_value(const std::vector<T>& values);

template <typename T, std::size_t N>
Value to_value(const std::array<T, N>& values);

template <typename T, typename Compare, typename Allocator>
Value to_value(const std::map<std::string, T, Compare, Allocator>& values);

template <typename T, typename Hash, typename Equal, typename Allocator>
Value to_value(const std::unordered_map<std::string, T, Hash, Equal, Allocator>& values);

template <typename T>
Value to_value(const std::vector<T>& values)
{
    ArrayValue result;
    result.reserve(values.size());
    for (const auto& value : values) result.push_back(to_value(value));
    return Value{std::move(result)};
}

template <typename T, std::size_t N>
Value to_value(const std::array<T, N>& values)
{
    ArrayValue result;
    result.reserve(N);
    for (const auto& value : values) result.push_back(to_value(value));
    return Value{std::move(result)};
}

template <typename T, typename Compare, typename Allocator>
Value to_value(const std::map<std::string, T, Compare, Allocator>& values)
{
    TableValue result;
    result.reserve(values.size());
    for (const auto& [key, value] : values) result.emplace(key, to_value(value));
    return Value{std::move(result)};
}

template <typename T, typename Hash, typename Equal, typename Allocator>
Value to_value(const std::unordered_map<std::string, T, Hash, Equal, Allocator>& values)
{
    TableValue result;
    result.reserve(values.size());
    for (const auto& [key, value] : values) result.emplace(key, to_value(value));
    return Value{std::move(result)};
}

struct TableEntry
{
    std::string key;
    Value       value;

    template <typename T>
    TableEntry(std::string key, T&& value)
        : key(std::move(key)), value(to_value(std::forward<T>(value)))
    {
    }
};

inline TableValue make_table(std::initializer_list<TableEntry> entries)
{
    TableValue result;
    result.reserve(entries.size());
    for (const auto& entry : entries) result.emplace(entry.key, entry.value);
    return result;
}

inline Value make_table_value(std::initializer_list<TableEntry> entries)
{
    return Value{make_table(entries)};
}

template <typename T>
Value make_array(const std::vector<T>& values)
{
    return to_value(values);
}

template <typename T, std::size_t N>
Value make_array(const std::array<T, N>& values)
{
    return to_value(values);
}

// we need this forward declaration to be able to create
// a map schema before knowing the full type
inline std::shared_ptr<Schema> make_open_table_schema(const Type& value_type)
{
    auto res                 = std::make_shared<Schema>();
    res->allow_extra_entries = true;
    res->extra_entry_type    = value_type;
    return res;
}

inline std::shared_ptr<Schema> make_open_table_schema(const Field& entry_field)
{
    if (!entry_field.m_unnamed)
        throw Error("A map entry field must be created with nullptr as its name");

    auto res                 = std::make_shared<Schema>();
    res->allow_extra_entries = true;
    res->extra_entry_field   = entry_field;
    return res;
}

inline std::string as_comma_separated_list(std::vector<std::string> values)
{
    std::sort(values.begin(), values.end());
    std::string res;

    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (i != 0) res += ", ";
        res += values[i];
    }

    return res;
}

inline std::string scalar_to_string(const Scalar& scalar)
{
    return std::visit(
        [](const auto& value) -> std::string {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, std::string>)
                return "'" + value + "'";
            else if constexpr (std::is_same_v<T, bool>)
                return value ? "true" : "false";
            else
                return std::to_string(value);
        },
        scalar);
}

inline std::vector<std::string> sorted_names(const std::unordered_set<std::string>& names)
{
    std::vector<std::string> result{names.begin(), names.end()};
    std::sort(result.begin(), result.end());
    return result;
}

inline std::vector<std::string> sorted_names(
    const std::unordered_map<std::string, std::shared_ptr<Schema>>& values)
{
    std::vector<std::string> names;
    names.reserve(values.size());
    for (const auto& [name, value] : values) names.push_back(name);
    std::sort(names.begin(), names.end());
    return names;
}

inline std::string child_parameter_path(std::string_view parent, std::string_view child)
{
    if (parent.empty()) return std::string{child};
    return std::string{parent} + "." + std::string{child};
}

inline void validate_type_definition(const Type& type, std::string_view path);

inline void validate_field_definition(const Field& field,
                                      std::string_view path,
                                      bool             allow_unnamed)
{
    const std::string field_path =
        field.m_unnamed ? std::string{path} : child_parameter_path(path, field.m_name);

    if (field.m_unnamed)
    {
        if (!allow_unnamed)
            throw Error("Schema field '" + field_path + "' must have a name");
        if (!field.m_name.empty())
            throw Error("An unnamed schema field cannot also have a name");
        if (field.m_default_value.has_value() || field.m_optional)
            throw Error("An unnamed field cannot have a default or be optional");
        if (!has_scalar_leaves_only(field.m_type))
            throw Error("Unnamed fields are only valid for scalar map entries or array elements");
    }
    else if (field.m_name.empty())
    {
        throw Error("Schema field names cannot be empty");
    }

    const auto leaf_kind = scalar_leaf_kind(field.m_type);
    const auto check_bound = [&](const std::optional<Scalar>& bound,
                                 std::string_view                 bound_name) {
        if (!bound.has_value()) return;
        if (!leaf_kind.has_value() || !is_numeric_kind(*leaf_kind))
        {
            throw Error("Schema field '" + field_path + "' has a " + std::string{bound_name} +
                        " bound but is not numeric");
        }

        if (!is_same_kind(*leaf_kind, raw_single_to_kind(*bound)))
        {
            throw Error("Schema field '" + field_path + "' has a " + std::string{bound_name} +
                        " bound with the wrong scalar type");
        }
    };

    check_bound(field.m_min, "minimum");
    check_bound(field.m_max, "maximum");

    if (field.m_min_elements.has_value())
    {
        if (!field.m_type.holds<ArrayType>())
            throw Error("Schema field '" + field_path + "' has a minimum array length constraint");
        if (field.m_min_elements.value() < 0)
            throw Error("Schema field '" + field_path + "' has a negative minimum array length");
    }

    if (field.m_max_elements.has_value())
    {
        if (!field.m_type.holds<ArrayType>())
            throw Error("Schema field '" + field_path + "' has a maximum array length constraint");
        if (field.m_max_elements.value() < 0)
            throw Error("Schema field '" + field_path + "' has a negative maximum array length");
    }

    if (field.m_min_elements.has_value() && field.m_max_elements.has_value() &&
        field.m_min_elements.value() > field.m_max_elements.value())
    {
        throw Error("Schema field '" + field_path +
                    "' has a minimum length greater than its maximum length");
    }

    if (field.m_allowed_values.has_value())
    {
        if (!leaf_kind.has_value())
            throw Error("Schema field '" + field_path + "' has allowed values but is not scalar");

        for (const auto& allowed : field.m_allowed_values.value())
        {
            if (!is_same_kind(*leaf_kind, raw_single_to_kind(allowed)))
                throw Error("Schema field '" + field_path +
                            "' has an allowed value with the wrong scalar type");
        }
    }

    validate_type_definition(field.m_type, field_path);

    if (field.m_array_element_field)
    {
        if (!field.m_type.holds<ArrayType>())
            throw Error("Schema field '" + field_path +
                        "' has an array element field but is not an array");
        validate_field_definition(*field.m_array_element_field,
                                  field_path + " <array element>",
                                  true);
    }

    if (field.m_default_value.has_value())
    {
        validate_value_against_field(
            field, field.m_default_value.value(), field_path + " (default)");
    }
}

inline void validate_schema_definition(const Schema& schema, std::string_view path)
{
    std::unordered_set<std::string> names;

    for (const auto& validator : schema.validators)
    {
        if (!validator)
            throw Error("Schema at '" + std::string{path} + "' has an empty validator");
    }

    for (const auto& field : schema.fields)
    {
        if (!names.insert(field.m_name).second)
        {
            throw Error("Schema has duplicate field '" +
                        child_parameter_path(path, field.m_name) + "'");
        }

        validate_field_definition(field, path, false);
    }

    if (!schema.allow_extra_entries &&
        (schema.extra_entry_type.has_value() || schema.extra_entry_field.has_value()))
    {
        throw Error("Schema at '" + std::string{path} +
                    "' has an entry specification but does not allow extra entries");
    }

    if (schema.extra_entry_field.has_value())
    {
        validate_field_definition(*schema.extra_entry_field,
                                  child_parameter_path(path, "<map entry>"),
                                  true);
    }
    else if (schema.extra_entry_type.has_value())
    {
        validate_type_definition(schema.extra_entry_type.value(),
                                 child_parameter_path(path, "<map entry>"));
    }
}

inline void validate_type_definition(const Type& type, std::string_view path)
{
    type.visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;

        if constexpr (std::is_same_v<T, ArrayType>)
        {
            validate_type_definition(*value.element_type, path);
        }
        else if constexpr (std::is_same_v<T, TableType>)
        {
            validate_schema_definition(*value.schema, path);
        }
        else if constexpr (std::is_same_v<T, TaggedTableType>)
        {
            for (const auto& tag : sorted_names(value.alternatives))
            {
                validate_schema_definition(
                    *value.alternatives.at(tag), child_parameter_path(path, tag));
            }
        }
    });
}

inline void Schema::validate() const
{
    validate_schema_definition(*this, "");
}

inline TableValue normalize_table_against_schema(const TableValue& raw_values,
                                                        const Schema&   schema,
                                                        std::string_view         path);

inline Value normalize_value_against_type(const Value& value,
                                                      const Type&     type,
                                                      std::string_view         path)
{
    // Normalization recursively validates container shape and applies nested table schemas. It
    // returns a separate value tree so defaults can be inserted without mutating parser output.
    validate_value_against_type(type, value, path);

    if (type.holds<SingleType>())
    {
        // Typed map entries reach normalization without a named field.
        validate_finite(value, path);
        return value;
    }

    if (type.holds<ArrayType>())
    {
        const auto& array_type = type.get<ArrayType>();
        const auto& arr        = value.get<ArrayValue>();

        ArrayValue out;
        out.reserve(arr.size());

        for (std::size_t i = 0; i < arr.size(); ++i)
        {
            out.push_back(
                normalize_value_against_type(arr[i],
                                             *array_type.element_type,
                                             std::string{path} + "[" + std::to_string(i) + "]"));
        }

        return Value{std::move(out)};
    }

    if (type.holds<TableType>())
    {
        const auto& table_type = type.get<TableType>();

        try
        {
            return Value{normalize_table_against_schema(
                value.get<TableValue>(), *table_type.schema, path)};
        }
        catch (...)
        {
            std::throw_with_nested(Error("Validation error when applying schema to '" +
                                                      std::string{path} + "'"));
        }
    }

    if (type.holds<TaggedTableType>())
    {
        const auto& tagged = type.get<TaggedTableType>();
        const auto& table  = value.get<TableValue>();
        const auto& tag    = std::get<std::string>(
            table.at(tagged.discriminator).get<Scalar>());
        const auto& schema = *tagged.alternatives.at(tag);

        try
        {
            return Value{normalize_table_against_schema(table, schema, path)};
        }
        catch (...)
        {
            std::throw_with_nested(Error("Validation error when applying tagged schema to '" +
                                        std::string{path} + "'"));
        }
    }

    throw Error("Internal error: unknown parameter type for parameter '" +
                             std::string{path} + "'");
}

inline TableValue normalize_table_against_schema(const TableValue& raw_values,
                                                        const Schema&   schema,
                                                        std::string_view         path)
{
    TableValue               values_out{};
    std::unordered_set<std::string> known_names;

    for (const auto& desc : schema.fields)
    {
        if (!known_names.insert(desc.m_name).second)
        {
            throw Error("Duplicate parameter field '" +
                                     child_parameter_path(path, desc.m_name) + "'");
        }
    }

    for (const auto& desc : schema.fields)
    {
        const std::string field_path = child_parameter_path(path, desc.m_name);
        const auto        it              = raw_values.find(desc.m_name);

        Value value;
        if (it != raw_values.end())
            value = it->second;
        else if (desc.m_default_value.has_value())
            value = desc.m_default_value.value();
        else if (desc.m_optional)
            continue;
        else
            throw Error("Missing required parameter '" + field_path +
                        "' of type `" + parameter_type_name(desc.m_type) + "`");

        try
        {
            validate_value_against_field(desc, value, field_path);
            values_out.emplace(desc.m_name,
                               normalize_value_against_type(value, desc.m_type, field_path));
        }
        catch (...)
        {
            std::throw_with_nested(
                Error("Error while parsing parameter '" + field_path + "'"));
        }
    }

    std::vector<std::string> raw_names;
    raw_names.reserve(raw_values.size());
    for (const auto& [name, value] : raw_values) raw_names.push_back(name);
    std::sort(raw_names.begin(), raw_names.end());

    for (const auto& name : raw_names)
    {
        if (known_names.contains(name))
        {
            continue;
        }

        const auto& value = raw_values.at(name);

        if (!schema.allow_extra_entries)
        {
            throw Error(
                "Unknown parameter '" + child_parameter_path(path, name) +
                "'. Known parameters are: [" +
                as_comma_separated_list(sorted_names(known_names)) + "]");
        }

        if (schema.extra_entry_field.has_value())
        {
            const auto entry_path = child_parameter_path(path, name);
            validate_value_against_field(*schema.extra_entry_field, value, entry_path);
            values_out.emplace(
                name,
                normalize_value_against_type(
                    value, schema.extra_entry_field->m_type, entry_path));
        }
        else if (schema.extra_entry_type.has_value())
        {
            values_out.emplace(
                name,
                normalize_value_against_type(
                    value, schema.extra_entry_type.value(), child_parameter_path(path, name)));
        }
        else
        {
            values_out.emplace(name, value);
        }
    }

    for (const auto& validator : schema.validators)
    {
        try
        {
            validator(values_out, path);
        }
        catch (...)
        {
            std::throw_with_nested(Error("Error while validating table '" +
                                        (path.empty() ? std::string{"<root>"}
                                                      : std::string{path}) +
                                        "'"));
        }
    }

    return values_out;
}

inline TableValue normalize_config_values(const TableValue& raw_values,
                                          const Schema&     schema,
                                          std::string_view  path)
{
    try
    {
        schema.validate();
        return normalize_value_against_type(raw_values, Type::table(schema), path)
            .get<TableValue>();
    }
    catch (const std::exception& error)
    {
        // Config is the validation boundary. Store the complete nested report in the
        // exception message so callers can log error.what() without extra boilerplate.
        throw Error(format_error(error));
    }
}

template <typename T>
concept HasSchema = requires(Schema schema)
{
    {
        T::schema()
    }
    ->std::same_as<Schema>;
};

template <typename T>
concept ConstructibleFromConfig = requires(const Config& config)
{
    {
        T::from_config(config)
    }
    ->std::same_as<T>;
};

struct Config
{
    // Construct this at the boundary between parsing and domain-object construction. After the
    // constructor succeeds, every declared key exists, defaults have been inserted, nested tables
    // are normalized, and field constraints have been checked.
    Config(const TableValue& raw_values,
                          const Schema&   schema,
                          const std::string&       outer_name = "")
        : values_(normalize_config_values(raw_values, schema, outer_name))
    {
    }

    bool contains(std::string_view name) const { return values_.contains(std::string{name}); }

    const Value& at(std::string_view name) const
    {
        const auto it = values_.find(std::string{name});
        if (it == values_.end())
        {
            throw Error("Missing validated parameter '" + std::string{name} + "'");
        }
        return it->second;
    }

    Config get_table(std::string_view name) const
    {
        const auto& value = at(name);

        if (!value.holds<TableValue>())
        {
            throw Error("Error when trying to access `" + std::string{name} +
                                     "` with `get_table`. It is not a table.");
        }

        return Config(value.get<TableValue>());
    }

    template <typename T>
    auto get_single(std::string_view name) const
    {
        // Domain types may opt in by defining:
        //   static T from_config(const Config&);
        // Primitive types are read directly from Scalar.
        const auto& value = at(name);

        if constexpr (ConstructibleFromConfig<T>)
        {
            if (!value.holds<TableValue>())
            {
                throw Error("Error when trying to access `" + std::string{name} +
                                         ". It is not a primitive type and therefore has to be "
                                         "constructed from a table.");
            }

            auto p = Config(value.get<TableValue>());

            try
            {
                return T::from_config(p);
            }
            catch (...)
            {
                std::throw_with_nested(Error(
                    "Error when applying `from_config` to '" + std::string{name} + "'"));
            }
        }
        else
        {
            return tiny_schema::get_single<T>(value, name);
        }
    }

    template <typename T>
    std::vector<T> get_array(std::string_view name) const
    {
        // Arrays of domain types additionally require static schema(); each table element is
        // validated against that schema before from_config is called.
        const auto& value = at(name);

        if (!value.holds<ArrayValue>())
        {
            throw Error("Expected parameter '" + std::string{name} +
                                     "' to be an array");
        }

        if constexpr (ConstructibleFromConfig<T>)
        {
            const auto& arr = value.get<ArrayValue>();

            std::vector<T> out;
            out.reserve(arr.size());

            for (std::size_t i = 0; i < arr.size(); ++i)
            {
                const auto& elem = arr[i];

                if (!elem.holds<TableValue>())
                {
                    throw Error("Expected element '" + std::string{name} + "[" +
                                             std::to_string(i) + "]' to be a table");
                }

                try
                {
                    out.push_back(T::from_config(
                        Config{elem.get<TableValue>(), T::schema()}));
                }
                catch (...)
                {
                    std::throw_with_nested(
                        Error("Error when applying `from_config` to '" +
                                           std::string{name} + "[" + std::to_string(i) + "]'"));
                }
            }

            return out;
        }
        else
        {
            return tiny_schema::get_array<T>(value, name);
        }
    }

    template <typename T>
    std::vector<T> get_flat_array(std::string_view name) const
    {
        return tiny_schema::get_flat_array<T>(at(name), name);
    }

    template <typename T, std::size_t Rank>
    Tensor<T, Rank> get_tensor(std::string_view name) const
    {
        return tiny_schema::get_tensor<T, Rank>(at(name), name);
    }

    template <typename T>
    std::unordered_map<std::string, T> get_map(std::string_view name) const
    {
        // Maps use table keys as map keys. T may be a primitive or a domain type implementing the
        // same schema()/from_config protocol used by get_array<T>().
        const auto& value = at(name);

        if (!value.holds<TableValue>())
        {
            throw Error("Expected parameter '" + std::string{name} +
                                     "' to be a table");
        }

        const auto& tbl = value.get<TableValue>();

        std::unordered_map<std::string, T> out;
        out.reserve(tbl.size());

        for (const auto& [key, elem] : tbl)
        {
            if constexpr (ConstructibleFromConfig<T>)
            {
                if (!elem.template holds<TableValue>())
                {
                    throw Error("Expected entry '" + std::string{name} + "." + key +
                                             "' to be a table");
                }

                try
                {
                    out.emplace(key,
                                T::from_config(Config{
                                    elem.template get<TableValue>(), T::schema()}));
                }
                catch (...)
                {
                    std::throw_with_nested(
                        Error("Error when applying `from_config` to '" +
                                           std::string{name} + "." + key + "'"));
                }
            }
            else
            {
                out.emplace(key, tiny_schema::get_single<T>(elem, std::string{name} + "." + key));
            }
        }

        return out;
    }

    const TableValue& values() const { return values_; }

   private:
    TableValue values_;

    // private constructor, that circumvents validation
    Config(const TableValue& raw_values) : values_(raw_values) {}
};

inline Value to_value(const Config& value)
{
    return to_value(value.values());
}

}  // namespace tiny_schema
