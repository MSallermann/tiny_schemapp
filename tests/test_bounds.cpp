#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>
#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

namespace
{
template <typename T>
Value scalar(T value)
{
    return Scalar{value};
}
}  // namespace

TEST_CASE("Exclusive float bounds reject equality without an epsilon")
{
    const Schema schema{Field::Float("value").greater_than(1.0).less_than(2.0)};
    for (double value : {0.5, 1.0, 2.0, 2.5})
        CHECK_THROWS_AS(Config({{"value", scalar(value)}}, schema), std::runtime_error);
    for (double value : {std::nextafter(1.0, 2.0), 1.5, std::nextafter(2.0, 1.0)})
        CHECK_NOTHROW(Config({{"value", scalar(value)}}, schema));

    const Schema positive{Field::Float("value").greater_than(0.0)};
    CHECK_THROWS_AS(Config({{"value", scalar(0.0)}}, positive), std::runtime_error);
    CHECK_THROWS_AS(Config({{"value", scalar(-0.0)}}, positive), std::runtime_error);
    CHECK_NOTHROW(Config({{"value", scalar(0.1)}}, positive));
}

TEST_CASE("Exclusive integer bounds compare directly even at integer limits")
{
    const Schema schema{Field::Int("value").greater_than(0).less_than(3)};
    for (int value : {-1, 0, 3, 4})
        CHECK_THROWS_AS(Config({{"value", scalar(value)}}, schema), std::runtime_error);
    for (int value : {1, 2}) CHECK_NOTHROW(Config({{"value", scalar(value)}}, schema));

    const auto low = std::numeric_limits<std::int64_t>::min();
    const auto high = std::numeric_limits<std::int64_t>::max();
    const Schema above_max{Field::Int("value").greater_than(high)};
    const Schema below_min{Field::Int("value").less_than(low)};
    CHECK_THROWS_AS(Config({{"value", scalar(high)}}, above_max), std::runtime_error);
    CHECK_THROWS_AS(Config({{"value", scalar(low)}}, below_min), std::runtime_error);

    const Schema bounded{Field::Int("value").min(low).max(high)};
    CHECK_NOTHROW(Config({{"value", scalar(low)}}, bounded));
    CHECK_NOTHROW(Config({{"value", scalar(high)}}, bounded));
    const Schema inside{Field::Int("value").greater_than(low).less_than(high)};
    CHECK_NOTHROW(Config({{"value", scalar(low + 1)}}, inside));
    CHECK_NOTHROW(Config({{"value", scalar(high - 1)}}, inside));
    CHECK_THROWS_AS(Config({{"value", scalar(low)}}, inside), Error);
    CHECK_THROWS_AS(Config({{"value", scalar(high)}}, inside), Error);
}

TEST_CASE("Inclusive bounds stay inclusive and the last bound setter wins")
{
    const TableValue zero{{"value", scalar(0.0)}};
    CHECK_NOTHROW(Config(zero, {Field::Float("value").min(0.0).max(0.0)}));
    CHECK_NOTHROW(Config(zero, {Field::Float("value").greater_than(0.0).min(0.0)}));
    CHECK_NOTHROW(Config(zero, {Field::Float("value").less_than(0.0).max(0.0)}));
    CHECK_THROWS_AS(Config(zero, {Field::Float("value").min(0.0).greater_than(0.0)}),
                    std::runtime_error);
    CHECK_THROWS_AS(Config(zero, {Field::Float("value").max(0.0).less_than(0.0)}),
                    std::runtime_error);
    CHECK_NOTHROW(
        Config(zero, {Field::Float("value").greater_than(0.0).greater_than(std::nullopt)}));
    CHECK_NOTHROW(Config(zero, {Field::Float("value").less_than(0.0).less_than(std::nullopt)}));

    CHECK_NOTHROW(Config(zero, {Field::Float("value").min(0.0).less_than(1.0)}));
    CHECK_NOTHROW(Config(zero, {Field::Float("value").greater_than(-1.0).max(0.0)}));
}

TEST_CASE("Exclusive bounds apply to nested array leaves and used defaults")
{
    const Schema schema{Field::Float("values").array().array().greater_than(0.0).less_than(1.0)};
    CHECK_NOTHROW(Config({{"values", to_value(std::vector<std::vector<double>>{{0.5}})}}, schema));
    CHECK_THROWS_AS(
        Config({{"values", to_value(std::vector<std::vector<double>>{{0.5, 0.0}})}}, schema),
        std::runtime_error);
    CHECK_THROWS_AS(Config({{"values", to_value(std::vector<std::vector<double>>{{1.0}})}}, schema),
                    std::runtime_error);

    CHECK_NOTHROW(Config({}, {Field::Float("value").greater_than(0.0).default_value(1.0)}));
    CHECK_THROWS_AS(Config({}, {Field::Float("value").greater_than(0.0).default_value(0.0)}),
                    std::runtime_error);
    CHECK_THROWS_AS(Config({}, {Field::Int("value").less_than(1).default_value(1)}),
                    std::runtime_error);
    CHECK_NOTHROW(Config({}, {Field::Int("values").array().greater_than(0).default_empty()}));
}

TEST_CASE("Exclusive bounds preserve numeric type checks and error messages")
{
    const Schema child{Field::Int("value")};
    CHECK_THROWS_AS(Field::Table("child", child).greater_than(0), Error);
    CHECK_THROWS_AS(Field::Map("child", child).less_than(1), Error);
    CHECK_THROWS_AS(Config({{"value", scalar(1.0)}}, {Field::Float("value").greater_than(0)}),
                    std::runtime_error);
    CHECK_THROWS_AS(Config({{"value", scalar(true)}}, {Field::Bool("value").less_than(true)}),
                    std::runtime_error);
    CHECK_THROWS_WITH_AS(
        Config({{"value", scalar(0.0)}}, Schema{Field::Float("value").greater_than(0.0)}),
        "value: expected a value > 0, got 0.", std::runtime_error);
}

TEST_CASE("Bounds and allowed values reject nonfinite metadata during definition validation")
{
    for (double invalid :
         {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
          std::numeric_limits<double>::quiet_NaN()})
    {
        for (auto field : {Field::Float("value"), Field::Number("value")})
        {
            for (auto constrained :
                 {Field{field}.min(invalid), Field{field}.max(invalid),
                  Field{field}.greater_than(invalid), Field{field}.less_than(invalid),
                  Field{field}.allowed_values({Scalar{1.0}, Scalar{invalid}})})
            {
                const Schema schema{constrained.optional()};
                CHECK_THROWS_WITH_AS(schema.validate(), doctest::Contains("finite"), Error);
                CHECK_THROWS_AS(Config({}, schema), Error);
                CHECK_THROWS_AS(Config(export_schema(schema), exported_schema_schema()), Error);
            }
        }
        CHECK_THROWS_AS(
            (Schema{Field::Scalar("value").allowed_values({Scalar{invalid}})}).validate(), Error);
    }
    const Schema unbounded{Field::Number("value").min(std::nullopt).max(std::nullopt)};
    for (double value : {std::numeric_limits<double>::lowest(), std::numeric_limits<double>::max()})
        CHECK_NOTHROW(Config(make_table({{"value", value}}), unbounded));
    CHECK_NOTHROW(Config(export_schema(unbounded), exported_schema_schema()));
}
