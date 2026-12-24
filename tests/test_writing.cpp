#include <doctest/doctest.h>

#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <limits>

#include <tiny_schema++/tiny_schema.hpp>

using namespace tiny_schema;

std::string write_from_other_translation_unit(const Config& parameters);

namespace
{
struct SerializableEntry
{
    int count;

    static Schema schema()
    {
        return {Field::Int("count").min(1),
                Field::String("label").default_value(Scalar{std::string{"entry"}})};
    }

    Config to_config() const
    {
        return {make_table({{"count", count}}), schema()};
    }
};

struct SerializableGroup
{
    std::vector<SerializableEntry> entries;
    std::map<std::string, SerializableEntry> named;

    Config to_config() const
    {
        return {make_table({{"entries", entries}, {"named", named}}),
                Schema{Field::Array("entries", SerializableEntry::schema()),
                       Field::Map("named", SerializableEntry::schema())}};
    }
};

struct TemporaryDirectory
{
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("tiny-schemapp-writing-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));

    TemporaryDirectory()
    {
        if (!std::filesystem::create_directory(path))
            throw std::runtime_error("Could not create test directory");
    }

    ~TemporaryDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

const auto nested_input = R"toml(
integer = 42
float = 42.0
enabled = true
disabled = false
text = "quotes: \" and \\ backslash\nnew line\ttab; unicode: α"
"key.with.dots" = "literal key"
"" = "empty key"
labels = ["first", "second"]
empty_array = []
empty_table = {}
empty_tables = [{}, {}]
matrix = [[1.0, 2.0], [], [3.0]]
nested_tables = [[{value = 1}], [{value = 2}]]
mixed = [1, "two", true, {nested = [3.0, 4.0]}]

[output]
file = "trajectory.xyz"
[output.options]
every = 100

[[moves]]
kind = "translate"
amplitude = 0.1
[[moves]]
kind = "pivot"
amplitude = 0.5

[presets."gentle.move"]
kind = "translate"
amplitude = 0.01
[presets.large]
kind = "translate"
amplitude = 1.0
)toml";
} // namespace

TEST_CASE("TOML output round-trips all raw shapes and escaped keys and strings")
{
    const auto expected = toml::parse(nested_input);
    const auto raw = toml_to_raw_parameters(expected);
    const auto tree = to_toml(raw);
    CHECK(tree == expected);

    const auto text = to_toml_string(raw);
    const auto reparsed = toml::parse(text);
    CHECK(reparsed == expected);
    CHECK(to_toml(toml_to_raw_parameters(reparsed)) == expected);
    CHECK(reparsed["integer"].is_integer());
    CHECK(reparsed["float"].is_floating_point());

    // Conversion owns its data and cannot mutate the raw input.
    auto modified = to_toml(raw);
    modified.insert_or_assign("integer", 7);
    CHECK(get_single<int>(raw.at("integer"), "integer") == 42);

    const TableValue with_nul{
        {"text", Scalar{std::string{"a\0b", 3}}}};
    CHECK(toml::parse(to_toml_string(with_nul))["text"].value<std::string>() ==
          std::string{"a\0b", 3});
    CHECK(toml::parse(to_toml_string(TableValue{})).empty());
}

TEST_CASE("TOML output preserves numeric boundaries and floating-point precision")
{
    for (const int value : {std::numeric_limits<int>::min(), 0, std::numeric_limits<int>::max()})
    {
        const TableValue raw{{"value", Scalar{value}}};
        const auto restored = toml_to_raw_parameters(toml::parse(to_toml_string(raw)));
        CHECK(get_single<int>(restored.at("value"), "value") == value);
    }
    for (const auto bits : {UINT64_C(0), UINT64_C(0x8000000000000000),
                            UINT64_C(0x3ff0000000000001), UINT64_C(0x3fb999999999999a),
                            UINT64_C(0x0010000000000000), UINT64_C(0x7fefffffffffffff)})
    {
        CAPTURE(bits);
        const TableValue raw{{"value", Scalar{std::bit_cast<double>(bits)}}};
        const auto restored = toml_to_raw_parameters(toml::parse(to_toml_string(raw)));
        const auto value = get_single<double>(restored.at("value"), "value");
        CHECK(std::bit_cast<std::uint64_t>(value) == bits);
    }
}

TEST_CASE("Validated TOML output includes defaults throughout nested containers")
{
    const Schema child_schema{
        Field::Int("count").default_value(5)};
    const Schema schema{
        Field::Bool("enabled").default_value(true),
        Field::String("labels").array().default_empty(),
        Field::Table("child", child_schema),
        Field::Array("entries", child_schema),
        Field::Map("named", child_schema)};
    const auto raw = toml_to_raw_parameters(toml::parse(R"(
child = {}
entries = [{}, {count = 9}]
named = {first = {}, second = {count = 7}}
)"));
    const Config config(raw, schema);
    const auto tree = to_toml(config);
    CHECK(tree["enabled"].value<bool>() == true);
    CHECK(tree["labels"].is_array());
    CHECK(tree["child"]["count"].value<int>() == 5);
    CHECK(tree["entries"][0]["count"].value<int>() == 5);
    CHECK(tree["named"]["first"]["count"].value<int>() == 5);
    CHECK_FALSE(to_toml(raw).contains("enabled"));

    const auto restored_raw = toml_to_raw_parameters(toml::parse(to_toml_string(config)));
    const Config restored(restored_raw, schema);
    CHECK(to_toml(restored) == tree);
    CHECK(toml::parse(write_from_other_translation_unit(config)) == tree);
}

TEST_CASE("TOML file output creates and overwrites files for raw and validated values")
{
    TemporaryDirectory directory;
    const auto filename = (directory.path / "output.toml").string();
    const auto raw = toml_to_raw_parameters(toml::parse(nested_input));
    write_toml_file(raw, filename);
    CHECK(to_toml(file_to_raw_parameters(filename)) == to_toml(raw));

    const Schema schema{Field::Int("steps").default_value(10)};
    const Config config({}, schema);
    write_toml_file(config, filename);
    CHECK(to_toml(file_to_raw_parameters(filename)) == to_toml(config));

    write_toml_file(TableValue{}, filename);
    CHECK(file_to_raw_parameters(filename).empty());
}

TEST_CASE("TOML writers accept domain objects and include nested defaults")
{
    const SerializableGroup group{{{2}, {3}}, {{"preset", {4}}}};
    const auto expected = toml::parse(R"toml(
entries = [{count = 2, label = "entry"}, {count = 3, label = "entry"}]
named = {preset = {count = 4, label = "entry"}}
)toml");

    CHECK(to_toml(group) == expected);
    CHECK(toml::parse(to_toml_string(group)) == expected);

    TemporaryDirectory directory;
    const auto filename = (directory.path / "group.toml").string();
    write_toml_file(group, filename);
    CHECK(toml::parse_file(filename) == expected);
}

TEST_CASE("Invalid domain objects fail before a TOML file is created or overwritten")
{
    const SerializableGroup invalid{{{2}, {0}}, {}};
    CHECK_THROWS_AS(to_toml(invalid), Error);
    CHECK_THROWS_AS(to_toml_string(invalid), Error);

    TemporaryDirectory directory;
    const auto filename = (directory.path / "group.toml").string();
    CHECK_THROWS_AS(write_toml_file(invalid, filename), Error);
    CHECK_FALSE(std::filesystem::exists(filename));

    const auto original = make_table({{"keep", "original"}});
    write_toml_file(original, filename);
    CHECK_THROWS_AS(write_toml_file(invalid, filename), Error);
    CHECK(toml::parse_file(filename) == to_toml(original));
}

TEST_CASE("TOML file output reports open failures with filename and nested I/O error")
{
    TemporaryDirectory directory;
    const auto filename = (directory.path / "missing-parent" / "output.toml").string();
    try
    {
        write_toml_file(TableValue{}, filename);
        FAIL("Expected file output to fail");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()} == "Error when trying to write " + filename);
        CHECK_THROWS_AS(std::rethrow_if_nested(error), std::ios_base::failure);
    }
    CHECK_THROWS_AS(write_toml_file(TableValue{}, directory.path.string()),
                    Error);
}

#ifdef __linux__
TEST_CASE("TOML file output reports buffered write failures")
{
    // /dev/full accepts opening but fails when buffered data is written on close.
    const TableValue raw{{"value", Scalar{42}}};
    CHECK_THROWS_WITH_AS(write_toml_file(raw, "/dev/full"),
                         "Error when trying to write /dev/full", Error);
}
#endif
