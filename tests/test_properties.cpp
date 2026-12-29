#include "fuzz_properties.hpp"

#include <doctest/doctest.h>
#include <filesystem>
#include <fstream>
#include <random>

TEST_CASE("Saved fuzz inputs satisfy validation and conversion properties")
{
    const auto directory = std::filesystem::path(TINY_SCHEMA_TEST_INPUT_DIR) / "fuzz_corpus";
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::directory_iterator(directory))
        if (entry.is_regular_file())
            paths.push_back(entry.path());
    std::sort(paths.begin(), paths.end());
    REQUIRE_FALSE(paths.empty());
    for (const auto& path : paths)
    {
        CAPTURE(path.string());
        std::ifstream file(path, std::ios::binary);
        REQUIRE(file.good());
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
        REQUIRE_NOTHROW(fuzz_properties::exercise(bytes));
    }
}

TEST_CASE("Generated values satisfy independent validation and conversion properties")
{
    // mt19937_64's sequence is specified; avoid platform-dependent distributions.
    constexpr std::uint64_t seed = 0x74696e795f736368;
    std::mt19937_64 random(seed);
    std::vector<std::uint8_t> bytes;
    for (unsigned trial = 0; trial < 3000; ++trial)
    {
        bytes.resize(random() % 513);
        for (auto& byte : bytes) byte = static_cast<std::uint8_t>(random());
        CAPTURE(seed);
        CAPTURE(trial);
        REQUIRE_NOTHROW(fuzz_properties::exercise(bytes));
    }
}

TEST_CASE("The tensor reference rejects widths that differ across planes")
{
    using namespace tiny_schema;
    const auto value = to_value(std::vector<std::vector<std::vector<std::int64_t>>>{
        {{1, 2}, {3, 4}}, {{5, 6, 7}, {8, 9, 10}}});
    const std::vector<Extent> extents(3, Extent::Dynamic);
    CHECK_FALSE(fuzz_properties::tensor_model<3>(value, extents).has_value());
    CHECK_NOTHROW(fuzz_properties::check_tensor<3>(value, extents));
}
