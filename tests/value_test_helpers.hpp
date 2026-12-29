// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Immediate converter reads for testing owned values and builder temporaries.
 */
#include <tiny_schema++/schema.hpp>

namespace
{
// The value stays alive throughout as<T>(); only the owning result escapes.
// This lets builder tests round-trip temporary values without borrowing a dead view.
template <typename T>
T read_value(const tiny_schema::Value& value, std::string_view path)
{
    return tiny_schema::ValueView(value, std::string{path}).template as<T>();
}
}  // namespace
