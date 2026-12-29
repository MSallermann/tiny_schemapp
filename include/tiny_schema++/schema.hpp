// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

// Public umbrella header. The implementation is split into dependency layers
// below impl/ while this include remains stable for library users.
#include "impl/value_core.hpp"
#include "impl/field.hpp"
#include "impl/access.hpp"
#include "impl/validation.hpp"
#include "impl/schema_definition.hpp"
#include "impl/conversion.hpp"
#include "impl/normalization.hpp"
#include "impl/config.hpp"
#include "impl/binding.hpp"
