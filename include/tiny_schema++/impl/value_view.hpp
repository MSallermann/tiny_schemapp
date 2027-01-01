// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Checked, borrowed views of values, arrays, and tables with diagnostic paths.
 */
#include "diagnostics.hpp"
#include "conversion_context.hpp"
#include <iterator>

namespace tiny_schema
{
// ValueView::as() needs the customization point before its definition and adapters
// in value_converters.hpp; no value builders are needed by the views.
template <typename T, typename Enable = void>
struct converter;

class ArrayView;
class TableView;

/**
 * @brief Read-only, borrowed access to a value with diagnostic path context.
 *
 * The source Value or owning Config must outlive this view and all derived views
 * and iterators. Do not replace its storage while views are in use. Copying a
 * view copies its path, not the underlying value. Rvalue Value inputs are rejected
 * to prevent directly borrowing a temporary.
 * @see Config::operator[], ArrayView, TableView
 */
class ValueView
{
   public:
    /**
     * @brief Borrows a value while keeping its diagnostic path in the view.
     * @param value Existing Value whose storage must remain alive and unchanged.
     * @param path Optional diagnostic label, copied/moved into this view; it does
     *             not navigate the value. Child views extend it with keys/indices.
     * No validation or conversion occurs. Temporaries are rejected to prevent a
     * directly dangling view; prefer config[name] when reading a Config.
     */
    explicit ValueView(const Value& value, std::string path = "")
        : value_(&value), path_(std::move(path))
    {
    }
    ValueView(Value&&, std::string = "") = delete;
    ValueView(const Value&&, std::string = "") = delete;

    /**
     * @brief Converts this value with converter<T> or an explicit local converter.
     * @tparam T Requested result type, such as double, std::vector<int>, or a domain type.
     * @tparam Converter Read policy, inferred from conversion when supplied.
     * @param conversion Borrowed for this call. A reader for the complete T takes
     *                   precedence; otherwise supported containers compose it for elements.
     * @param context Borrowed per-call application options; forwarded to nested conversion.
     * @return The reader's T, without changing the source value.
     *
     * Defaults return owned values; custom converters must document any borrowing.
     * No schema is inferred or applied by the view itself.
     * @throws Error For conversion failure. Library diagnostics already carry the
     *               failing path; user exceptions are wrapped once with this path.
     *               format_error() includes the original nested cause.
     * @code
     * auto count = config["count"].as<int>();
     * auto child = config["child"].as<Child>(child_binding);
     * @endcode
     */
    template <typename T, typename Converter = converter<T>>
        requires(!std::same_as<Converter, ReadContext>)
    T as(const Converter& conversion = {}, const ReadContext& context = {}) const
    {
        try
        {
            // Reading only needs read(); a converter may intentionally have no writer.
            if constexpr (requires {
                              { conversion.read(*this, context) } -> std::same_as<T>;
                          })
                return conversion.read(*this, context);
            else if constexpr (requires {
                                   { conversion.read(*this) } -> std::same_as<T>;
                               })
                return conversion.read(*this);
            else if constexpr (requires {
                                   {
                                       converter<T>{}.read(*this, conversion, context)
                                   } -> std::same_as<T>;
                               })
                return converter<T>{}.read(*this, conversion, context);
            else if constexpr (requires {
                                   { converter<T>{}.read(*this, conversion) } -> std::same_as<T>;
                               })
                return converter<T>{}.read(*this, conversion);
            else
            {
                static_assert(
                    detail::always_false_v<T>,
                    "tiny_schema: no value reader for this type and converter. Define "
                    "converter<T>::read(), pass an explicit field converter (nested records use "
                    "field(declaration, member(pointer).convert_with(nested_binding))), or read a "
                    "schema-only binding with bind<T>(schema).construct(...).");
                throw Error("tiny_schema: no value reader for this type and converter");
            }
        }
        catch (const detail::ValueError&)
        {
            throw;
        }
        catch (...)
        {
            std::throw_with_nested(
                detail::ValueError(detail::value_location(path_) + ": conversion failed."));
        }
    }

    /** @brief Reads with the default converter and explicit per-call context. */
    template <typename T>
    T as(const ReadContext& context) const
    {
        return as<T>(converter<T>{}, context);
    }

    /**
     * @brief Opens this value for indexed or sequential array inspection.
     * @return An ArrayView borrowing the same storage and owning a copy of its path.
     * @throws Error If the underlying value is not an array.
     * Elements are converted lazily, e.g. view.as_array()[0].as<double>().
     */
    ArrayView as_array() const;
    /**
     * @brief Opens this value for named table lookups or entry iteration.
     * @return A TableView borrowing the same storage and owning a copy of its path.
     * @throws Error If the underlying value is not a table.
     * Example: view.as_table()["name"].as<std::string>(). No child schema is applied.
     */
    TableView as_table() const;
    /**
     * @brief Exposes the diagnostic location used by this view and converter errors.
     * @return Text borrowing this ValueView's path string, possibly empty.
     * The string_view is valid only while this particular view's path storage lives;
     * copy to std::string when retaining it beyond the view's lifetime.
     */
    std::string_view path() const
    {
        return path_;
    }
    /**
     * @brief Exposes the underlying raw value for custom converters or format adapters.
     * @return A const reference borrowing the source Value, not this view's path storage.
     * The source owner must remain alive and unchanged. Prefer as<T>(), as_array(),
     * or as_table() when checked conversion and diagnostic paths are needed.
     */
    const Value& value() const
    {
        return *value_;
    }

   private:
    const Value* value_;
    std::string path_;
};

/**
 * @brief Checked, iterable view of array elements without exposing storage containers.
 *
 * Obtained from ValueView::as_array(). Indexing and iteration yield ValueView
 * objects with paths such as "atoms[2]". Iterators borrow the source array, not
 * the ArrayView object, and therefore may outlive the view but not its owner.
 */
class ArrayView
{
   public:
    /** @brief Returns the outer element count; nested arrays each count as one element. */
    std::size_t size() const
    {
        return values_->size();
    }
    /** @brief Returns true exactly when size() is zero; performs no conversion. */
    bool empty() const
    {
        return values_->empty();
    }
    /**
     * @brief Looks up an element without copying or converting its value.
     * @param index Zero-based outer-array position.
     * @return A borrowed ValueView with an appended diagnostic index, such as "atoms[2]".
     * @throws Error If index >= size(). The source array must outlive the returned view.
     */
    ValueView at(std::size_t index) const
    {
        if (index >= size())
            throw Error("Array index out of bounds at '" + path_ + "'");
        return ValueView((*values_)[index], path_ + "[" + std::to_string(index) + "]");
    }
    /**
     * @brief Performs checked array indexing, equivalent to at(index).
     * @param index Zero-based position, strictly less than size().
     * @return A borrowed element view; use .as<T>() to obtain an application value.
     * @throws Error If index is out of bounds.
     */
    ValueView operator[](std::size_t index) const
    {
        return at(index);
    }

    /**
     * @brief Input iterator yielding element views by value in array order.
     * Iterators own their diagnostic paths and borrow the array storage. Only
     * initialized, non-end iterators may be dereferenced or incremented.
     */
    class iterator
    {
       public:
        using value_type = ValueView;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::input_iterator_tag;
        /// @brief Creates an unbound iterator; assign a begin()/end() result before use.
        iterator() = default;
        /// @brief Returns the current borrowed element view; an end position throws Error.
        ValueView operator*() const
        {
            if (index_ >= values_->size())
                throw Error("Array index out of bounds at '" + path_ + "'");
            return ValueView((*values_)[index_], path_ + "[" + std::to_string(index_) + "]");
        }
        /// @brief Advances to the next position and returns this iterator; requires non-end.
        iterator& operator++()
        {
            ++index_;
            return *this;
        }
        /// @brief Advances and returns the previous iterator value; requires non-end.
        iterator operator++(int)
        {
            auto previous = *this;
            ++*this;
            return previous;
        }
        /// @brief Compares source array and position with other; diagnostic paths are ignored.
        bool operator==(const iterator& other) const
        {
            return values_ == other.values_ && index_ == other.index_;
        }

       private:
        iterator(const ArrayValue* values, std::size_t index, std::string path)
            : values_(values), index_(index), path_(std::move(path))
        {
        }
        const ArrayValue* values_ = nullptr;
        std::size_t index_ = 0;
        std::string path_;
        friend class ArrayView;
    };
    /**
     * @brief Returns an iterator to the first element, or end() when empty.
     * @return An iterator borrowing the array; suitable for `for (auto value : array)`.
     */
    iterator begin() const
    {
        return iterator(values_, 0, path_);
    }
    /** @brief Returns the past-the-end iterator, used only for iteration comparisons. */
    iterator end() const
    {
        return iterator(values_, size(), path_);
    }

   private:
    ArrayView(const ArrayValue& values, std::string path) : values_(&values), path_(std::move(path))
    {
    }
    const ArrayValue* values_;
    std::string path_;
    friend class ValueView;
};

/**
 * @brief Checked, iterable view of a table with borrowed keys and values.
 *
 * Obtained from ValueView::as_table(). Iteration supports structured bindings
 * `for (auto [key, value] : table)`. Order is unspecified. Keys, child views, and
 * iterators require the source table to remain alive with its storage unchanged.
 */
class TableView
{
   public:
    /** @brief Returns the number of immediate entries, including any normalized defaults. */
    std::size_t size() const
    {
        return values_->size();
    }
    /** @brief Returns true exactly when this table has no entries. */
    bool empty() const
    {
        return values_->empty();
    }
    /**
     * @brief Checks whether a literal key exists without inserting or converting anything.
     * @param key Immediate entry name; dots are literal, not a nested path expression.
     * @return True when the entry exists. Use before lookup for optional entries.
     */
    bool contains(std::string_view key) const
    {
        return values_->contains(std::string{key});
    }
    /**
     * @brief Looks up a named entry and extends its diagnostic path.
     * @param key Literal immediate key; no recursive path lookup is performed.
     * @return A borrowed ValueView, with a path such as "output.every".
     * @throws Error If key is absent. The source table must outlive the result.
     */
    ValueView at(std::string_view key) const
    {
        const auto it = values_->find(std::string{key});
        auto path = detail::child_parameter_path(path_, key);
        if (it == values_->end())
            throw detail::ValueError(path + ": missing table entry.");
        return ValueView(it->second, std::move(path));
    }
    /**
     * @brief Performs checked table lookup, equivalent to at(key).
     * @param key Literal immediate key to read.
     * @return A borrowed entry view; use .as<T>() for conversion.
     * @throws Error If key is absent; unlike a mutable map's operator[], never inserts.
     */
    ValueView operator[](std::string_view key) const
    {
        return at(key);
    }
    /// @brief Iteration result; both key and value borrow the source table.
    struct Entry
    {
        std::string_view key;
        ValueView value;
    };
    /**
     * @brief Input iterator yielding borrowed key/value entries in unspecified order.
     * Supports structured bindings. Only non-end iterators obtained from the same
     * table may be dereferenced/incremented; default-constructed iterators are unbound.
     */
    class iterator
    {
       public:
        using value_type = Entry;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::input_iterator_tag;
        /// @brief Creates an unbound iterator; assign begin()/end() before traversal.
        iterator() = default;
        /// @brief Returns the current borrowed key and value view; requires a non-end iterator.
        Entry operator*() const
        {
            return {current_->first, ValueView(current_->second, detail::child_parameter_path(
                                                                     path_, current_->first))};
        }
        /// @brief Advances to the next entry and returns this iterator; requires non-end.
        iterator& operator++()
        {
            ++current_;
            return *this;
        }
        /// @brief Advances and returns the previous iterator value; requires non-end.
        iterator operator++(int)
        {
            auto previous = *this;
            ++*this;
            return previous;
        }
        /// @brief Compares positions; other must refer to the same table.
        bool operator==(const iterator& other) const
        {
            return current_ == other.current_;
        }

       private:
        iterator(TableValue::const_iterator current, std::string path)
            : current_(current), path_(std::move(path))
        {
        }
        TableValue::const_iterator current_{};
        std::string path_;
        friend class TableView;
    };
    /**
     * @brief Returns the first table iterator, or end() when empty.
     * @return A borrowing iterator for `for (auto [key, value] : table)`.
     * Traversal order is unspecified and must not be used as declaration order.
     */
    iterator begin() const
    {
        return iterator(values_->begin(), path_);
    }
    /** @brief Returns the past-the-end iterator; do not dereference or increment it. */
    iterator end() const
    {
        return iterator(values_->end(), path_);
    }

   private:
    TableView(const TableValue& values, std::string path) : values_(&values), path_(std::move(path))
    {
    }
    const TableValue* values_;
    std::string path_;
    friend class ValueView;
    template <typename>
    friend class RecordBinding;
};

inline ArrayView ValueView::as_array() const
{
    if (!value_->holds<ArrayValue>())
        throw detail::ValueError(detail::type_mismatch(path_, "an array", *value_));
    return ArrayView(value_->get<ArrayValue>(), path_);
}

inline TableView ValueView::as_table() const
{
    if (!value_->holds<TableValue>())
        throw detail::ValueError(detail::type_mismatch(path_, "a table", *value_));
    return TableView(value_->get<TableValue>(), path_);
}

}  // namespace tiny_schema
