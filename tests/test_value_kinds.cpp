#include <doctest/doctest.h>

#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

TEST_CASE("Any preserves arbitrary value trees and ordinary field presence rules")
{
    const auto raw = make_table_value(
        {{"mixed", ArrayValue{to_value(1), to_value("text"), make_table_value({{"flag", true}})}}});
    const Schema schema{Field::Any("payload").default_value(raw)};
    const Config config({}, schema);
    const auto& values =
        config.values().at("payload").get<TableValue>().at("mixed").get<ArrayValue>();
    CHECK(std::get<std::int64_t>(values[0].get<Scalar>()) == 1);
    CHECK(std::get<std::string>(values[1].get<Scalar>()) == "text");
    CHECK(std::get<bool>(values[2].get<TableValue>().at("flag").get<Scalar>()));

    auto copy = config.values();
    copy.at("payload").get<TableValue>().clear();
    CHECK(config.values().at("payload").get<TableValue>().size() == 1);
    CHECK_NOTHROW(Config(make_table({{"payload", 1}}), schema));
    CHECK_NOTHROW(Config(make_table({{"payload", ArrayValue{raw, to_value(false)}}}), schema));
    CHECK_THROWS_WITH_AS(Config({}, Schema{Field::Any("payload")}),
                         doctest::Contains("payload: missing required value"), Error);
    CHECK_THROWS_AS(Config(make_table({{"unknown", 1}}), schema), Error);
    CHECK_THROWS_AS(Field::Any("payload").min(0), Error);
    CHECK_THROWS_AS(Field::Any("payload").allowed_values({Scalar{1}}), Error);
}

TEST_CASE("Scalar choices preserve storage kinds and reject containers")
{
    const ArrayValue mixed{to_value(1), to_value(1.5), to_value(true), to_value("text")};
    const Config config(make_table({{"values", mixed}}), Schema{Field::Scalar("values").array()});
    const auto& values = config.values().at("values").get<ArrayValue>();
    for (std::size_t i = 0; i < mixed.size(); ++i)
        CHECK(values[i].get<Scalar>() == mixed[i].get<Scalar>());
    CHECK_THROWS_WITH_AS(Config(make_table({{"values", ArrayValue{make_table_value({})}}}),
                                Schema{Field::Scalar("values").array()}),
                         doctest::Contains("values[0]: expected a scalar"), Error);

    const Schema numbers{Field::Number("value")};
    for (const auto& value : {to_value(1), to_value(1.5)})
    {
        const Config number(make_table({{"value", value}}), numbers);
        CHECK(number.values().at("value").get<Scalar>() == value.get<Scalar>());
    }
    for (const auto& value :
         {to_value(true), to_value("1"), Value{ArrayValue{}}, make_table_value({})})
        CHECK_THROWS_WITH_AS(Config(make_table({{"value", value}}), numbers),
                             doctest::Contains("value: expected a number"), Error);
    CHECK_THROWS_AS((Schema{Field::Number("value").default_value(true)}).validate(), Error);
    CHECK_THROWS_AS((Schema{Field::Scalar("value").default_value(make_table_value({}))}).validate(),
                    Error);
    CHECK_THROWS_AS(
        Config(make_table({{"value", std::numeric_limits<double>::infinity()}}), numbers), Error);
}

TEST_CASE("Selected scalar kinds compose with constrained arrays and maps")
{
    const auto choice = Field::Scalar(no_name, {IntKind{}, StringKind{}})
                            .allowed_values({Scalar{1}, Scalar{std::string{"auto"}}});
    const Schema schema{Field::Array("items", choice), Field::Map("options", choice)};
    CHECK_NOTHROW(Config(make_table({{"items", ArrayValue{to_value(1), to_value("auto")}},
                                     {"options", make_table_value({{"a", "auto"}})}}),
                         schema));
    CHECK_THROWS_AS(Config(make_table({{"items", ArrayValue{to_value(1.0)}},
                                       {"options", make_table_value({})}}),
                           schema),
                    Error);
    CHECK_THROWS_AS(
        Config(make_table({{"items", ArrayValue{}}, {"options", make_table_value({{"a", true}})}}),
               schema),
        Error);
    CHECK_THROWS_AS(Type::scalar({}), Error);
    CHECK_THROWS_AS(
        (Schema{Field::Scalar("v", {IntKind{}}).allowed_values({Scalar{1.0}})}).validate(), Error);
    CHECK_THROWS_AS((Schema{Field::Scalar("v").min(0)}).validate(), Error);
    CHECK_NOTHROW((Schema{Field::Number("v").allowed_values({Scalar{1}, Scalar{1.5}})}).validate());
}

TEST_CASE("Numeric scalar choices compare mixed bounds without rounding large integers")
{
    const Schema schema{Field::Number("v").min(0).max(0.5)};
    CHECK_NOTHROW(Config(make_table({{"v", 0}}), schema));
    CHECK_NOTHROW(Config(make_table({{"v", 0.25}}), schema));
    CHECK_THROWS_AS(Config(make_table({{"v", -0.5}}), schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"v", 1}}), schema), Error);
    CHECK_NOTHROW(Config(make_table({{"v", 1}}), {Field::Number("v").less_than(1.5)}));
    CHECK_NOTHROW(Config(make_table({{"v", -1}}), {Field::Number("v").greater_than(-1.5)}));
    CHECK_NOTHROW(Config(make_table({{"v", -1.5}}), {Field::Number("v").less_than(-1)}));

    constexpr std::int64_t large = INT64_C(9007199254740993);
    CHECK_NOTHROW(Config(make_table({{"v", large}}), {Field::Number("v").greater_than(0x1p53)}));
    CHECK_THROWS_AS(Config(make_table({{"v", large}}), {Field::Number("v").max(0x1p53)}), Error);
    CHECK_THROWS_AS(Config(make_table({{"v", 0x1p53}}), {Field::Number("v").min(large)}), Error);
    CHECK_NOTHROW(Config(make_table({{"v", std::numeric_limits<std::int64_t>::max()}}),
                         {Field::Number("v").less_than(0x1p63)}));
    CHECK_THROWS_AS(Config(make_table({{"v", 0x1p63}}),
                           {Field::Number("v").max(std::numeric_limits<std::int64_t>::max())}),
                    Error);
    CHECK_NOTHROW(Config(make_table({{"v", std::numeric_limits<std::int64_t>::min()}}),
                         {Field::Number("v").min(-0x1p63)}));
    CHECK_THROWS_AS(Config(make_table({{"v", std::numeric_limits<std::int64_t>::min()}}),
                           {Field::Number("v").greater_than(-0x1p63)}),
                    Error);
}

TEST_CASE("Exported fields declare arbitrary defaults and scalar metadata without validators")
{
    const auto meta = exported_schema_schema();
    const Schema source{
        Field::Any("payload").default_value(
            make_table_value({{"nested", ArrayValue{to_value(1), to_value(false)}}})),
        Field::Number("number").min(0),
        Field::Scalar("choice").allowed_values({Scalar{1}, Scalar{std::string{"auto"}}})};
    auto exported = export_schema(source);
    CHECK_NOTHROW(Config(exported, meta));
    CHECK_NOTHROW(Config(export_schema(meta), meta));
    auto& fields = exported.at("fields").get<ArrayValue>();
    auto& number = fields[1].get<TableValue>();
    SUBCASE("Bounds reject booleans")
    {
        number.at("min") = to_value(false);
        CHECK_THROWS_WITH_AS(Config(exported, meta),
                             doctest::Contains("fields[1].min: expected a number"), Error);
    }
    SUBCASE("Allowed values reject nested containers")
    {
        number.emplace("allowed_values", ArrayValue{make_table_value({})});
        CHECK_THROWS_WITH_AS(Config(exported, meta),
                             doctest::Contains("fields[1].allowed_values[0]: expected a scalar"),
                             Error);
    }
    SUBCASE("Scalar choices expose their permitted kinds")
    {
        auto& type = number.at("type").get<TableValue>();
        const auto& kinds = type.at("kinds").get<ArrayValue>();
        REQUIRE(kinds.size() == 2);
        CHECK(std::get<std::string>(kinds[0].get<Scalar>()) == "Float");
        CHECK(std::get<std::string>(kinds[1].get<Scalar>()) == "Int");
        type.at("kinds") = Value{ArrayValue{to_value("Table")}};
        CHECK_THROWS_AS(Config(exported, meta), Error);
    }
}
