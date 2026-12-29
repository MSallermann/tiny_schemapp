// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Checked, borrowed views of values, arrays, and tables with diagnostic paths.
 */
#include "conversion.hpp"
#include <iterator>

namespace tiny_schema
{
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
    /// @brief Borrows value and owns a copy of the optional diagnostic path.
    explicit ValueView(const Value& value, std::string path = "")
        : value_(&value), path_(std::move(path))
    {
    }
    ValueView(Value&&, std::string = "") = delete;
    ValueView(const Value&&, std::string = "") = delete;

    /**
     * @brief Converts this value with converter<T> or an explicit local converter.
     *
     * Defaults return owned values; custom converters must document any borrowing.
     * No schema is inferred or applied by the view itself.
     * @throws Error Wraps converter exceptions with this path; format_error()
     *               includes the original nested cause.
     */
    template <typename T, typename Converter = converter<T>>
    T as(const Converter& conversion = {}) const
    {
        try
        {
            // Reading only needs read(); a converter may intentionally have no writer.
            if constexpr (requires {
                              { conversion.read(*this) } -> std::same_as<T>;
                          })
                return conversion.read(*this);
            else
                return converter<T>{}.read(*this, conversion);
        }
        catch (...)
        {
            std::throw_with_nested(Error("Error converting value '" + path_ + "'"));
        }
    }

    /// @brief Borrows the array contents; throws Error if this is not an array.
    ArrayView as_array() const;
    /// @brief Borrows the table contents; throws Error if this is not a table.
    TableView as_table() const;
    /// @brief Returns diagnostic text borrowing this view's own path storage.
    std::string_view path() const
    {
        return path_;
    }
    /// @brief Borrows the underlying Value for low-level interoperability.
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
    std::size_t size() const
    {
        return values_->size();
    }
    bool empty() const
    {
        return values_->empty();
    }
    /// @brief Borrows an element; throws Error when index >= size().
    ValueView at(std::size_t index) const
    {
        if (index >= size())
            throw Error("Array index out of bounds at '" + path_ + "'");
        return ValueView((*values_)[index], path_ + "[" + std::to_string(index) + "]");
    }
    /// @brief Checked indexing, equivalent to at(index).
    ValueView operator[](std::size_t index) const
    {
        return at(index);
    }

    class iterator
    {
       public:
        using value_type = ValueView;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::input_iterator_tag;
        iterator() = default;
        ValueView operator*() const
        {
            if (index_ >= values_->size())
                throw Error("Array index out of bounds at '" + path_ + "'");
            return ValueView((*values_)[index_], path_ + "[" + std::to_string(index_) + "]");
        }
        iterator& operator++()
        {
            ++index_;
            return *this;
        }
        iterator operator++(int)
        {
            auto previous = *this;
            ++*this;
            return previous;
        }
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
    iterator begin() const
    {
        return iterator(values_, 0, path_);
    }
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
    std::size_t size() const
    {
        return values_->size();
    }
    bool empty() const
    {
        return values_->empty();
    }
    /// @brief Checks whether a key exists without inserting an entry.
    bool contains(std::string_view key) const
    {
        return values_->contains(std::string{key});
    }
    /// @brief Borrows an entry and extends its diagnostic path; missing keys throw Error.
    ValueView at(std::string_view key) const
    {
        const auto it = values_->find(std::string{key});
        auto path = detail::child_parameter_path(path_, key);
        if (it == values_->end())
            throw Error("Missing table entry '" + path + "'");
        return ValueView(it->second, std::move(path));
    }
    /// @brief Checked lookup, equivalent to at(key); never inserts a missing key.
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
    class iterator
    {
       public:
        using value_type = Entry;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::input_iterator_tag;
        iterator() = default;
        Entry operator*() const
        {
            return {current_->first, ValueView(current_->second, detail::child_parameter_path(
                                                                     path_, current_->first))};
        }
        iterator& operator++()
        {
            ++current_;
            return *this;
        }
        iterator operator++(int)
        {
            auto previous = *this;
            ++*this;
            return previous;
        }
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
    iterator begin() const
    {
        return iterator(values_->begin(), path_);
    }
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
};

inline ArrayView ValueView::as_array() const
{
    if (!value_->holds<ArrayValue>())
        throw Error("Expected an array at '" + path_ + "'");
    return ArrayView(value_->get<ArrayValue>(), path_);
}

inline TableView ValueView::as_table() const
{
    if (!value_->holds<TableValue>())
        throw Error("Expected a table at '" + path_ + "'");
    return TableView(value_->get<TableValue>(), path_);
}

}  // namespace tiny_schema
