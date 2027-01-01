#include "value_test_helpers.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>

#include <tiny_schema++/tiny_schema.hpp>

using namespace tiny_schema;

namespace schema_toml = tiny_schema::toml;

TEST_CASE("TOML writing rejects invalid UTF-8 instead of changing its representation")
{
    // Cover invalid leaders, overlong encodings, surrogates, out-of-range scalars and truncation
    // in every emitted position; valid multibyte keys and values must still round-trip unchanged.
    for (const std::string text :
         {"\xff", "\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82"})
    {
        CHECK_THROWS_WITH_AS(schema_toml::to_string(make_table({{"text", text}})),
                             doctest::Contains("valid UTF-8"), Error);
        CHECK_THROWS_WITH_AS(schema_toml::to_string(make_table({{text, 1}})),
                             doctest::Contains("valid UTF-8"), Error);
        CHECK_THROWS_WITH_AS(
            schema_toml::to_string(make_table({{"items", std::vector<std::string>{text}}})),
            doctest::Contains("items[0]"), Error);
    }
    const std::string valid = "\xc3\xbf\xe2\x82\xac\xf0\x9f\x98\x80";
    const auto text = schema_toml::to_string(make_table({{valid, valid}}));
    CHECK(::toml::parse(text)[valid].value<std::string>() == valid);
}

TEST_CASE("Unsupported TOML values identify their complete nested location")
{
    // Crossing both a table and an array must not discard the location of an unsupported date.
    const auto input = ::toml::parse("[outer]\nitems = [{date = 1979-05-27}]\n");
    CHECK_THROWS_WITH_AS(schema_toml::to_raw_parameters(input),
                         doctest::Contains("outer.items[0].date"), Error);
}

TableValue load_from_other_translation_unit(std::string_view filename);

namespace
{
struct Item
{
    int value;

    static Schema schema()
    {
        return {Field::Int("value").min(1)};
    }

    static Item from_config(const Config& p)
    {
        return {p.get<int>("value")};
    }
};

Schema example_schema()
{
    return {Field::Float("temperature").min(0.0),
            Field::Bool("enabled"),
            Field::Int("indices").array().min_elements(1),
            Field::Table("child", {Field::Int("count"), Field::String("label").default_value(
                                                            Scalar{std::string{"default"}})}),
            Field::Table("entries", Item::schema()).array(),
            Field::Map("named", Item::schema())};
}
}  // namespace

TEST_CASE("TOML files load and validate through the public header")
{
    const auto filename = std::string{TINY_SCHEMA_TEST_INPUT_DIR} + "/example.toml";
    const auto raw = schema_toml::from_file(filename);
    const Config p(raw, example_schema(), filename);

    CHECK(p.get<double>("temperature") == doctest::Approx(300.0));
    CHECK(p.get<bool>("enabled"));
    CHECK(p.get<std::vector<int>>("indices") == std::vector<int>{1, 2, 3});
    CHECK(p.get<Config>("child").get<int>("count") == 2);
    CHECK(p.get<Config>("child").get<std::string>("label") == "default");
    CHECK(p.get<std::vector<Item>>("entries").at(0).value == 4);
    CHECK(p.get<std::unordered_map<std::string, Item>>("named").at("first").value == 5);

    // Both translation units include the full library and exercise the file loader.
    const Config other(load_from_other_translation_unit(filename), example_schema());
    CHECK(other.get<double>("temperature") == doctest::Approx(300.0));
}

TEST_CASE("TOML conversion preserves strict scalar types and nested arrays")
{
    const auto raw = schema_toml::to_raw_parameters(::toml::parse(R"(
integer = 42
float = 42.0
text = "hello"
matrix = [[1, 2], [3, 4]]
)"));
    const Schema schema{Field::Int("integer"), Field::Float("float"), Field::String("text"),
                        Field::Int("matrix").array().array()};
    const Config p(raw, schema);

    CHECK(p.get<int>("integer") == 42);
    CHECK(p.get<double>("float") == doctest::Approx(42.0));
    CHECK(p.get<std::string>("text") == "hello");
    const auto matrix = p.get<Tensor<int, 2>>("matrix");
    CHECK(matrix.shape() == std::array<std::size_t, 2>{2, 2});
    CHECK(matrix(1, 0) == 3);
    CHECK(matrix(1, 1) == 4);
    CHECK_THROWS_AS(p.get<double>("integer"), Error);
}

TEST_CASE("TOML serialization omits null table entries")
{
    const auto table =
        schema_toml::to_table(make_table({{"present", 1}, {"missing", Value{Null{}}}}));
    REQUIRE(table.contains("present"));
    CHECK_FALSE(table.contains("missing"));

    CHECK_THROWS_WITH_AS(schema_toml::to_table(make_table({{"values", ArrayValue{Value{Null{}}}}})),
                         doctest::Contains("null array element"), Error);
}

TEST_CASE("TOML loading reports parse and unsupported-type errors")
{
    CHECK_THROWS_AS(
        schema_toml::from_file(std::string{TINY_SCHEMA_TEST_INPUT_DIR} + "/missing.toml"), Error);
    CHECK_THROWS_AS((void)::toml::parse("value = ["), ::toml::parse_error);
    CHECK_THROWS_AS(schema_toml::to_raw_parameters(::toml::parse("date = 2026-12-22")), Error);
}

TEST_CASE("TOML integers preserve supported boundaries and reject overflow")
{
    for (int value : {std::numeric_limits<int>::min(), -1, 0, std::numeric_limits<int>::max()})
    {
        const auto raw =
            schema_toml::to_raw_parameters(::toml::parse("value = " + std::to_string(value)));
        CHECK(read_value<int>(raw.at("value"), "value") == value);
    }

    for (const std::int64_t value :
         {INT64_C(5000000000), INT64_C(-5000000000), std::numeric_limits<std::int64_t>::max(),
          std::numeric_limits<std::int64_t>::min()})
    {
        CAPTURE(value);
        const auto text = std::to_string(value);
        const auto raw = schema_toml::to_raw_parameters(::toml::parse(
            "value = " + text + "\nvalues = [1, " + text + "]\n[child]\nvalue = " + text));
        const Config config(raw, {Field::Int("value"), Field::Int("values").array(),
                                  Field::Table("child", {Field::Int("value")})});
        CHECK(config.get<std::int64_t>("value") == value);
        CHECK(config.get<std::vector<std::int64_t>>("values") ==
              std::vector<std::int64_t>{1, value});
        CHECK(config.get<Config>("child").get<std::int64_t>("value") == value);
        CHECK_THROWS_AS(config.get<std::int32_t>("value"), Error);
    }

    CHECK_THROWS_AS((void)::toml::parse("value = 9223372036854775808"), ::toml::parse_error);
    CHECK_THROWS_AS((void)::toml::parse("value = -9223372036854775809"), ::toml::parse_error);
}

TEST_CASE("TOML non-finite map entries fail schema validation")
{
    const Schema schema{Field::Map("weights", Type::single(FloatKind{}))};
    for (const auto* value : {"nan", "inf", "-inf"})
    {
        const auto raw =
            schema_toml::to_raw_parameters(::toml::parse(std::string{"[weights]\nbad = "} + value));
        CHECK_THROWS_AS(Config(raw, schema), std::runtime_error);
    }
}
