// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

/** @file
 * @brief libFuzzer entry point; unexpected exceptions and failed properties produce reproducers.
 */
#include "fuzz_properties.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    fuzz_properties::exercise(std::span{data, size});
    return 0;
}
