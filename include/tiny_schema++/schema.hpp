// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

/** @file
 * @brief Public entry point for schemas, configurations, converters, and bindings.
 * Public declarations live in tiny_schema; detail contains implementation helpers.
 * Specialize tiny_schema::converter<T> for application-owned conversion policies.
 */
#include "impl/value_core.hpp"
#include "impl/field.hpp"
#include "impl/access.hpp"
#include "impl/validation.hpp"
#include "impl/schema_definition.hpp"
#include "impl/value_converters.hpp"
#include "impl/value_builders.hpp"
#include "impl/normalization.hpp"
#include "impl/config.hpp"
#include "impl/schema_export.hpp"
#include "impl/default_value_converters.hpp"
#include "impl/binding.hpp"
