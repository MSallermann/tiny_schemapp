// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Named schema fields with fluent defaults, constraints, and container declarations.
 */
#include "value_core.hpp"

namespace tiny_schema
{
// Explicit name argument for a field that describes an array element or map entry.
struct NoNameTag
{
};

inline constexpr NoNameTag no_name{};

/**
 * @brief One named table field, including its type, defaults, and constraints.
 *
 * Float, Int, Bool, and String declare scalars; Table declares fixed nested keys;
 * Map declares arbitrary string keys with a shared value type; Array (or array())
 * declares repeated values. Fields without defaults are required unless optional.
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
    std::optional<Value> m_default_value = std::nullopt;
    std::optional<Scalar> m_min = std::nullopt;
    std::optional<Scalar> m_max = std::nullopt;
    bool m_min_exclusive = false;
    bool m_max_exclusive = false;
    std::optional<int> m_min_elements = std::nullopt;
    std::optional<int> m_max_elements = std::nullopt;
    std::optional<std::vector<Scalar>> m_allowed_values = std::nullopt;

    Field(std::string name, Type type) : m_name(std::move(name)), m_type(std::move(type)) {}

    Field(NoNameTag, Type type) : m_type(std::move(type)), m_unnamed(true) {}

    static Field Table(const std::string& name, const Schema& schema)
    {
        return Field{name, Type::table(schema)};
    }

    static Field Map(const std::string& name, const Type& value_type)
    {
        return Field{name, Type::table(detail::make_open_table_schema(value_type))};
    }

    static Field Map(const std::string& name, const Field& entry_field);

    static Field Map(const std::string& name, const Schema& schema)
    {
        return Field{name, Type::table(detail::make_open_table_schema(Type::table(schema)))};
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

    static Field Single(NoNameTag, const SingleParameterKind& kind)
    {
        return Field{no_name, Type::single(kind)};
    }

    inline static auto Float(const std::string& name)
    {
        return Field::Single(name, FloatKind{});
    }

    inline static auto Float(NoNameTag)
    {
        return Field::Single(no_name, FloatKind{});
    }

    inline static auto Int(const std::string& name)
    {
        return Field::Single(name, IntKind{});
    }

    inline static auto Int(NoNameTag)
    {
        return Field::Single(no_name, IntKind{});
    }

    inline static auto Bool(const std::string& name)
    {
        return Field::Single(name, BoolKind{});
    }

    inline static auto Bool(NoNameTag)
    {
        return Field::Single(no_name, BoolKind{});
    }

    inline static auto String(const std::string& name)
    {
        return Field::Single(name, StringKind{});
    }

    inline static auto String(NoNameTag)
    {
        return Field::Single(no_name, StringKind{});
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

    Field& array(std::optional<std::size_t> exact_elements = std::nullopt, bool rectangular = false)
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
        if (extents.empty())
            throw Error("A tensor field needs at least one extent");
        if (!m_type.holds<SingleType>())
            throw Error("The fluent `tensor` modifier can only be used on a scalar field");

        std::vector<Extent> reversed(extents);
        std::reverse(reversed.begin(), reversed.end());
        for (const auto& extent : reversed) array(extent.size, true);
        return *this;
    }

    /** @brief Describe a rectangular nested scalar array with exact or dynamic extents. */
    static Field Tensor(const std::string& name, std::initializer_list<Extent> extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        return Tensor(name, std::vector<Extent>{extents}, kind);
    }

    static Field Tensor(const std::string& name, const std::vector<std::size_t>& extents,
                        const SingleParameterKind& kind = FloatKind{})
    {
        std::vector<Extent> tensor_extents;
        tensor_extents.reserve(extents.size());
        for (const auto extent : extents) tensor_extents.emplace_back(extent);
        return Tensor(name, tensor_extents, kind);
    }

    static Field Tensor(const std::string& name, const std::vector<Extent>& extents,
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
    static Field Tagged(const std::string& name, const std::string& discriminator,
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

    Field& default_value(std::string value)
    {
        return default_value(Scalar{std::move(value)});
    }

    template <typename T>
        requires(std::is_arithmetic_v<T>)
    Field& default_value(T value)
    {
        if constexpr (std::is_same_v<T, bool>)
        {
            return default_value(Scalar{value});
        }
        else if constexpr (std::is_floating_point_v<T>)
        {
            return default_value(Scalar{static_cast<double>(value)});
        }
        else
        {
            if (!std::in_range<std::int64_t>(value))
                throw Error(
                    "Integral value is outside tiny_schema's supported signed 64-bit range");
            return default_value(Scalar{static_cast<std::int64_t>(value)});
        }
    }

    Field& default_value(const char* value)
    {
        return default_value(std::string{value});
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
        if (min.has_value() && !detail::scalar_leaf_kind(m_type))
            throw Error("`min` is not valid for table-valued parameter '" + m_name + "'");
        this->m_min = std::move(min);
        m_min_exclusive = false;
        return *this;
    }

    Field& max(std::optional<Scalar> max)
    {
        if (max.has_value() && !detail::scalar_leaf_kind(m_type))
            throw Error("`max` is not valid for table-valued parameter '" + m_name + "'");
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
            throw Error("`min_elements` is only valid for array parameter '" + m_name + "'");
        this->m_min_elements = min_elements;
        return *this;
    }

    Field& max_elements(std::optional<int> max_elements)
    {
        if (max_elements.has_value() && !m_type.holds<ArrayType>())
            throw Error("`max_elements` is only valid for array parameter '" + m_name + "'");
        this->m_max_elements = max_elements;
        return *this;
    }

    Field& allowed_values(std::initializer_list<Scalar> values)
    {
        if (!detail::scalar_leaf_kind(m_type))
            throw Error("`allowed_values` is not valid for table-valued parameter '" + m_name +
                        "'");
        this->m_allowed_values = std::vector<Scalar>{values};
        return *this;
    }

    Field& allowed_values(std::initializer_list<const char*> values)
    {
        std::vector<Scalar> converted;
        converted.reserve(values.size());
        for (const char* value : values) converted.emplace_back(std::string{value});
        return allowed_values(std::move(converted));
    }

    Field& allowed_values(std::vector<Scalar> values)
    {
        if (!detail::scalar_leaf_kind(m_type))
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
    if (!detail::scalar_leaf_kind(element_field.m_type))
        throw Error("A constrained array element must contain scalar values or arrays");

    Field result{name, Type::array(element_field.m_type)};
    result.m_array_element_field = std::make_shared<Field>(element_field);
    return result;
}

}  // namespace tiny_schema
