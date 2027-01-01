// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief TOML parsing and writing for schema values and validated configurations.
 */
#include <fstream>
#include <sstream>

#include <toml++/toml.hpp>

#include "schema.hpp"

namespace tiny_schema
{
namespace toml
{
/**
 * @brief Copies a parsed TOML table into the format-independent value model.
 * @param tbl Parsed toml++ table, borrowed only during the call.
 * @return An independent TableValue containing nested arrays/tables and supported scalars.
 * @throws Error For unsupported scalar kinds, including TOML dates and times.
 * Does not apply a schema. Use Config(to_raw_parameters(tbl), schema) to normalize
 * and validate in-memory TOML. Integer and floating-point kinds remain distinct.
 */
inline TableValue to_raw_parameters(const ::toml::table& tbl);

namespace detail
{
/** @internal @brief Reads a supported TOML scalar or reports its key on failure. */
inline Scalar node_to_raw_single(const ::toml::node& node, const std::string& key)
{
    if (node.is_floating_point())
        return *node.value<double>();
    if (node.is_integer())
        return *node.value<std::int64_t>();
    if (node.is_boolean())
        return *node.value<bool>();
    if (node.is_string())
        return *node.value<std::string>();

    throw Error("Unsupported scalar value for parameter '" + key + "'");
}

/** @internal @brief Recursively copies TOML nodes into owned schema values. */
inline Value node_to_raw_value(const ::toml::node& node, const std::string& key)
{
    if (const auto* tbl = node.as_table())
    {
        // Retain the parent path while descending; restarting at to_raw_parameters() loses it.
        TableValue values;
        values.reserve(tbl->size());
        for (const auto& [name, child] : *tbl)
            values.emplace(std::string{name.str()},
                           node_to_raw_value(
                               child, tiny_schema::detail::child_parameter_path(key, name.str())));
        return Value{std::move(values)};
    }

    if (const auto* arr = node.as_array())
    {
        ArrayValue values;
        values.reserve(arr->size());

        // Include indices so unsupported values identify their exact nested location.
        for (std::size_t index = 0; index < arr->size(); ++index)
        {
            values.push_back(
                node_to_raw_value((*arr)[index], key + "[" + std::to_string(index) + "]"));
        }

        return Value{std::move(values)};
    }

    return Value{node_to_raw_single(node, key)};
}

}  // namespace detail

inline TableValue to_raw_parameters(const ::toml::table& tbl)
{
    TableValue values{};
    values.reserve(tbl.size());

    for (const auto& [name, node] : tbl)
    {
        const auto key = std::string{name.str()};
        // Quote literal keys containing dots or brackets instead of presenting them as nested
        // paths.
        values.emplace(key, detail::node_to_raw_value(
                                node, tiny_schema::detail::child_parameter_path("", key)));
    }

    return values;
}

/**
 * @brief Parses a TOML file into raw values without applying a schema.
 * @param filename Filesystem path; relative paths use the process's working directory.
 * @return An owning TableValue, independent of the file and parser storage.
 * @throws Error On read/parse failure or unsupported TOML values. The filename is
 *               included and the original exception is nested; use format_error().
 * Use load(filename, binding) to parse, validate, and construct an object in one call.
 */
inline TableValue from_file(const std::string_view filename)
{
    try
    {
        auto tbl = ::toml::parse_file(filename);
        return to_raw_parameters(tbl);
    }
    catch (...)
    {
        std::throw_with_nested(Error("Error when trying to parse " + std::string{filename}));
    }
}

/**
 * @brief Loads a table under an explicit schema, then uses the default or local converter.
 * @tparam T Result type, selected explicitly by the caller.
 * @tparam Conversion Read policy, inferred from conversion or defaulting to converter<T>.
 * @param filename TOML input path, relative to the working directory if not absolute.
 * @param schema Contract applied to the parsed root table before conversion.
 * @param conversion Borrowed read policy for the whole T or supported container elements.
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 * @return The converted T. Custom converters must not retain references to the
 *         temporary parsed/normalized values after this call returns.
 * @throws Error On parsing, validation, or conversion failure, nesting the cause
 *               under a message containing filename.
 * The supplied schema and any schema enforced by conversion both apply. If a
 * binding alone defines the complete contract, load(filename, binding) applies
 * it without this independent initial validation step.
 * @code
 * auto config = tiny_schema::toml::load<Config>("input.toml", schema);
 * auto settings = tiny_schema::toml::load<Settings>("input.toml", schema, converter);
 * @endcode
 */
template <typename T, typename Conversion = converter<T>>
    requires tiny_schema::detail::ReadableAs<T, Conversion>
T load(std::string_view filename, const Schema& schema, const Conversion& conversion = {},
       const ReadContext& context = {})
{
    try
    {
        Config config(from_file(filename), schema);
        const Value value{std::move(config).values()};
        return ValueView(value).template as<T>(conversion, context);
    }
    catch (...)
    {
        std::throw_with_nested(
            Error("Error when loading configuration from " + std::string{filename}));
    }
}

/** @brief Loads with an explicit schema, default conversion, and application context. */
template <typename T>
    requires tiny_schema::detail::ReadableAs<T, converter<T>>
T load(std::string_view filename, const Schema& schema, const ReadContext& context)
{
    return load<T>(filename, schema, converter<T>{}, context);
}

/**
 * @brief Loads a domain type that supplies a static schema() method.
 * @tparam T Type with T::schema() convertible to Schema and a default readable converter<T>.
 * @param filename Input TOML path.
 * @param context Borrowed per-call application options passed to the domain reader.
 * @return T after validation with T::schema() and reading through converter<T>.
 * @throws Error For failures inside the explicit-schema load operation, with filename
 *               and nested cause. Exceptions from evaluating T::schema() propagate.
 * Use load(filename, binding) for types described by an external binding.
 */
template <typename T>
    requires tiny_schema::detail::ReadableAs<T, converter<T>> && requires {
        { T::schema() } -> std::convertible_to<Schema>;
    }
T load(std::string_view filename, const ReadContext& context = {})
{
    return load<T>(filename, T::schema(), converter<T>{}, context);
}

namespace detail
{
/**
 * @internal
 * @brief Parses directly into a binding, which owns both validation and construction.
 * This path has no independent caller-supplied schema to apply before conversion.
 */
template <typename Binding>
auto load_binding(std::string_view filename, const Binding& binding, const ReadContext& context)
{
    try
    {
        const Value value{from_file(filename)};
        return binding.read(ValueView(value), context);
    }
    catch (...)
    {
        std::throw_with_nested(
            Error("Error when loading configuration from " + std::string{filename}));
    }
}
}  // namespace detail

/**
 * @brief Loads a record using one binding for root validation and construction.
 * @tparam T Record type, inferred from binding.
 * @param filename Input TOML path.
 * @param binding Record binding, borrowed for the call; supplies fields, defaults,
 *                validators, converters, and the construction policy.
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 * @return An owning T; no explicit load<T> argument is needed.
 * @throws Error On file, schema, value, or construction failure, with filename and nested cause.
 * Root validators run once in this operation. Nested bindings still enforce their
 * own contracts independently of their containing field declarations.
 * @code
 * auto settings = tiny_schema::toml::load("input.toml", settings_binding);
 * @endcode
 */
template <typename T>
T load(std::string_view filename, const RecordBinding<T>& binding, const ReadContext& context = {})
{
    return detail::load_binding(filename, binding, context);
}

/**
 * @brief Loads a root table through a tagged binding and its storage adapter.
 * @tparam ValueType Complete application result type, inferred from binding.
 * @tparam Storage Adapter used by the binding to wrap concrete payloads.
 * @param filename Input TOML path; the root must contain the binding's discriminator.
 * @param binding Tagged binding with at least one payload case, borrowed for the call.
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 * @return The selected payload in the binding's ValueType storage.
 * @throws Error On file/conversion failure, including missing or unknown tags;
 *               filename and the nested cause are preserved.
 * The selected payload's validators run before the tagged validators. Payload
 * construction receives the normalized fields with the discriminator removed.
 */
template <typename ValueType, typename Storage>
ValueType load(std::string_view filename, const TaggedBinding<ValueType, Storage>& binding,
               const ReadContext& context = {})
{
    return detail::load_binding(filename, binding, context);
}

/**
 * @brief Copies a raw schema-value table into a toml++ tree.
 * @param values Input table, including any nested arrays or tables.
 * @return An independent ::toml::table. Named maps are represented as TOML tables.
 * No schema is applied, and source formatting/comments are not represented in Value.
 * Null table entries are omitted because TOML has no null literal; null array elements
 * are rejected because omitting them would change the array's meaning.
 * @throws Error For invalid UTF-8 in emitted keys or string values, or null array elements.
 * Use the converter overload for application objects or Config.
 */
inline ::toml::table to_table(const TableValue& values);

namespace detail
{
/** @internal @brief Rejects invalid Unicode before toml++ can change its byte sequence. */
inline void require_utf8(std::string_view text, std::string_view path)
{
    const auto fail = [&]
    { throw Error(std::string{path} + ": TOML strings and keys require valid UTF-8"); };
    for (std::size_t i = 0; i < text.size();)
    {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (first < 0x80)
            continue;
        std::size_t remaining;
        unsigned int code;
        unsigned int minimum;
        // Only these leading-byte ranges can start a valid multibyte Unicode scalar value.
        if (first >= 0xc2 && first <= 0xdf)
        {
            remaining = 1;
            code = first & 0x1fU;
            minimum = 0x80;
        }
        else if (first >= 0xe0 && first <= 0xef)
        {
            remaining = 2;
            code = first & 0x0fU;
            minimum = 0x800;
        }
        else if (first >= 0xf0 && first <= 0xf4)
        {
            remaining = 3;
            code = first & 0x07U;
            minimum = 0x10000;
        }
        else
        {
            fail();
            return;
        }
        // Reject truncation before reading continuation bytes beyond the input.
        if (remaining > text.size() - i)
            fail();
        for (std::size_t j = 0; j < remaining; ++j)
        {
            const auto next = static_cast<unsigned char>(text[i++]);
            if ((next & 0xc0U) != 0x80U)
                fail();
            code = (code << 6U) | (next & 0x3fU);
        }
        // Exclude overlong encodings, values beyond Unicode, and UTF-16 surrogate code points.
        if (code < minimum || code > 0x10ffffU || (code >= 0xd800U && code <= 0xdfffU))
            fail();
    }
}

inline ::toml::table raw_table_to_table(const TableValue& values, const std::string& path);

/** @internal @brief Recursively writes array elements into an owning TOML array. */
inline ::toml::array raw_array_to_table(const ArrayValue& values, const std::string& path)
{
    ::toml::array result;
    result.reserve(values.size());
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        const auto& value = values[i];
        // Carry the index through both table and array recursion so write errors stay actionable.
        const auto element_path = path + "[" + std::to_string(i) + "]";
        if (value.holds<TableValue>())
        {
            result.push_back(raw_table_to_table(value.get<TableValue>(), element_path));
        }
        else if (value.holds<ArrayValue>())
        {
            result.push_back(raw_array_to_table(value.get<ArrayValue>(), element_path));
        }
        else if (value.holds<Null>())
        {
            throw Error(element_path + ": TOML cannot represent a null array element");
        }
        else
        {
            std::visit(
                [&](const auto& scalar)
                {
                    // Validate bytes before toml++ formatting can change an invalid string.
                    if constexpr (std::is_same_v<std::decay_t<decltype(scalar)>, std::string>)
                        require_utf8(scalar, element_path);
                    result.push_back(scalar);
                },
                value.get<Scalar>());
        }
    }
    return result;
}
inline ::toml::table raw_table_to_table(const TableValue& values, const std::string& path)
{
    // Keep an internal path-aware entry point for tables nested inside other tables or arrays.
    ::toml::table result;
    for (const auto& entry : values)
    {
        const auto& name = entry.first;
        const auto& value = entry.second;
        if (value.holds<Null>())
        {
            // TOML has no null literal. A null table entry is the in-memory
            // representation of an absent optional key, so omit it.
            continue;
        }
        // Check only emitted keys: a Null entry and its key have already been omitted above.
        const auto field_path = tiny_schema::detail::child_parameter_path(path, name);
        require_utf8(name, field_path);
        if (value.holds<TableValue>())
        {
            result.insert(name, raw_table_to_table(value.get<TableValue>(), field_path));
        }
        else if (value.holds<ArrayValue>())
        {
            result.insert(name, raw_array_to_table(value.get<ArrayValue>(), field_path));
        }
        else
        {
            std::visit(
                [&](const auto& scalar)
                {
                    // Invalid string bytes must fail rather than be rewritten by the formatter.
                    if constexpr (std::is_same_v<std::decay_t<decltype(scalar)>, std::string>)
                        require_utf8(scalar, field_path);
                    result.insert(name, scalar);
                },
                value.get<Scalar>());
        }
    }
    return result;
}
}  // namespace detail

inline ::toml::table to_table(const TableValue& values)
{
    // The public conversion starts at the root; recursive calls retain their accumulated path.
    return detail::raw_table_to_table(values, "");
}

/**
 * @brief Converts an application value to an independent TOML table.
 * @tparam T Source type, inferred from value.
 * @tparam Conversion Write policy, inferred or defaulting to converter<T>.
 * @param value Source object, borrowed during conversion.
 * @param conversion Local writer or binding; its output must be a table Value.
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 * @return A ::toml::table suitable for further toml++ processing.
 * @throws Error If the converter produces a scalar/array root. Other converter
 *               exceptions propagate unchanged; a binding also validates its output.
 * Example: tiny_schema::toml::to_table(settings, settings_binding).
 */
template <typename T, typename Conversion = converter<T>>
    requires(tiny_schema::detail::WritableAs<T, Conversion>)::toml::table
to_table(const T& value, const Conversion& conversion = {}, const WriteContext& context = {})
{
    const auto encoded = to_value(value, conversion, context);
    if (!encoded.template holds<TableValue>())
        throw Error("TOML serialization requires a table at the root");
    return to_table(encoded.template get<TableValue>());
}

/**
 * @brief Serializes an object or configuration as TOML text.
 * @tparam T Source type, inferred from value.
 * @tparam Conversion Write policy, inferred or defaulting to converter<T>.
 * @param value Object whose representation must have a table at its root.
 * @param conversion Borrowed local writer or binding; omitted for default conversion.
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 * @return An owning TOML string formatted by toml++; original comments/layout are not retained.
 * @throws Error If the converted root is not a table or binding validation fails.
 * Other conversion/formatting exceptions propagate. No file is written.
 */
template <typename T, typename Conversion = converter<T>>
    requires(tiny_schema::detail::WritableAs<T, Conversion>)
std::string to_string(const T& value, const Conversion& conversion = {},
                      const WriteContext& context = {})
{
    std::ostringstream output;
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << ::toml::toml_formatter{to_table(value, conversion, context)};
    return output.str();
}

/**
 * @brief Creates or overwrites a file with the object's TOML representation.
 * @tparam T Source type, inferred from value.
 * @tparam Conversion Write policy, inferred or defaulting to converter<T>.
 * @param value Source object or Config, borrowed during serialization.
 * @param filename Destination path; existing contents are replaced after conversion succeeds.
 * @param conversion Local writer or binding; the output root must be a table.
 * @throws Error On conversion, formatting, open, write, or close failure; includes
 *               filename and nests the original cause for format_error().
 * Conversion finishes before the file is opened, so a conversion error leaves an
 * existing file untouched. Writing is not atomic: an I/O failure may leave a partial
 * file. Parent directories must already exist.
 * @code
 * tiny_schema::toml::write_file(settings, "resolved.toml", settings_binding);
 * @endcode
 * @param context Borrowed per-call application options; forwarded to nested conversion.
 */
template <typename T, typename Conversion = converter<T>>
    requires(tiny_schema::detail::WritableAs<T, Conversion>)
void write_file(const T& value, std::string_view filename, const Conversion& conversion = {},
                const WriteContext& context = {})
{
    try
    {
        // Finish conversion before opening/truncating the destination.
        const auto text = to_string(value, conversion, context);
        std::ofstream output;
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.open(std::string{filename}, std::ios::out | std::ios::binary | std::ios::trunc);
        output << text;
        output.close();
    }
    catch (...)
    {
        std::throw_with_nested(Error("Error when trying to write " + std::string{filename}));
    }
}

/** @brief Converts with the default writer and per-call application context. */
template <typename T>
    requires(tiny_schema::detail::WritableAs<T, converter<T>>)::toml::table
to_table(const T& value, const WriteContext& context)
{
    return to_table(value, converter<T>{}, context);
}

/** @brief Formats with the default writer and per-call application context. */
template <typename T>
    requires tiny_schema::detail::WritableAs<T, converter<T>>
std::string to_string(const T& value, const WriteContext& context)
{
    return to_string(value, converter<T>{}, context);
}

/** @brief Writes with the default converter and per-call application context. */
template <typename T>
    requires tiny_schema::detail::WritableAs<T, converter<T>>
void write_file(const T& value, std::string_view filename, const WriteContext& context)
{
    write_file(value, filename, converter<T>{}, context);
}

}  // namespace toml
}  // namespace tiny_schema
