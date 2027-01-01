#include <doctest/doctest.h>

#include <cstdint>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include <tiny_schema++/schema.hpp>

#include "value_test_helpers.hpp"

using namespace tiny_schema;

namespace
{
static_assert(tiny_schema::detail::is_same_kind(
    tiny_schema::detail::raw_single_to_kind(Scalar{std::int64_t{3}}), IntKind{}));
static_assert(tiny_schema::detail::is_same_kind(
    tiny_schema::detail::raw_single_to_kind(Scalar{2.5}), FloatKind{}));
static_assert(tiny_schema::detail::is_same_kind(
    tiny_schema::detail::raw_single_to_kind(Scalar{true}), BoolKind{}));
static_assert(tiny_schema::detail::single_kind_to_str(StringKind{}) == "string");
static_assert(!tiny_schema::detail::is_same_kind(IntKind{}, FloatKind{}));
static_assert(tiny_schema::detail::is_numeric_kind(IntKind{}) &&
              tiny_schema::detail::is_numeric_kind(FloatKind{}));
static_assert(!tiny_schema::detail::is_numeric_kind(BoolKind{}) &&
              !tiny_schema::detail::is_numeric_kind(StringKind{}));
static_assert(detail::tensor_element_count(std::array<std::size_t, 3>{2, 3, 4}) == 24);
static_assert(detail::tensor_element_count(std::array<std::size_t, 2>{2, 0}) == 0);
static_assert(detail::tensor_row_major_strides(std::array<std::size_t, 3>{2, 3, 4}) ==
              std::array<std::size_t, 3>{12, 4, 1});
static_assert(detail::tensor_row_major_strides(std::array<std::size_t, 2>{2, 0}) ==
              std::array<std::size_t, 2>{0, 0});
static_assert(
    []
    {
        const Tensor<int, 2> tensor({2, 3}, {1, 2, 3, 4, 5, 6});
        return tensor.shape() == std::array<std::size_t, 2>{2, 3} && tensor.data().size() == 6 &&
               tensor(0, 2) == 3 && tensor(1, 0) == 4;
    }());

template <typename T>
Value scalar(T value)
{
    return Value{Scalar{std::move(value)}};
}

struct Entry
{
    int value;

    static Schema schema()
    {
        return {Field::Int("value").min(1)};
    }

    static Entry from_config(const Config& parameters)
    {
        return {parameters.get<int>("value")};
    }

    Config to_config() const
    {
        return {make_table({{"value", value}}), schema()};
    }
};
}  // namespace

TEST_CASE("Schema normalizes defaults and nested values")
{
    const Schema child_schema{Field::Int("count").min(1),
                              Field::String("label").default_value(Scalar{std::string{"x"}})};
    const Schema schema{Field::Float("temperature"), Field::Int("indices").array().default_empty(),
                        Field::Table("child", child_schema)};

    const TableValue raw{{"temperature", scalar(300.0)},
                         {"child", TableValue{{"count", scalar(2)}}}};

    const Config parameters(raw, schema, "simulation");

    CHECK(parameters.get<double>("temperature") == doctest::Approx(300.0));
    CHECK(parameters.get<std::vector<int>>("indices").empty());

    const auto child = parameters.get<Config>("child");
    CHECK(child.get<int>("count") == 2);
    CHECK(child.get<std::string>("label") == "x");
}

TEST_CASE("Empty table defaults apply child defaults and validators")
{
    bool validated = false;
    Schema output{Field::Int("every").default_value(100),
                  Field::String("labels").array().default_empty()};
    output.add_validator(
        [&](const Config& config)
        {
            CHECK(config.get<int>("every") > 0);
            validated = true;
        });
    const Schema schema{Field::Table("output", output).default_empty(),
                        Field::Map("counts", Type::single(IntKind{})).default_empty()};

    const Config absent({}, schema);
    CHECK(absent.get<Config>("output").get<int>("every") == 100);
    CHECK(absent.get<Config>("output").get<std::vector<std::string>>("labels").empty());
    CHECK(absent.get<Config>("counts").values().empty());
    CHECK(validated);

    const Config present(make_table({{"output", make_table({{"every", 5}})}}), schema);
    CHECK(present.get<Config>("output").get<int>("every") == 5);
}

TEST_CASE("Empty defaults require a container and preserve its validation")
{
    CHECK_THROWS_WITH_AS(Field::Int("count").default_empty(),
                         doctest::Contains("requires an array or table field"), Error);
    CHECK_THROWS_AS(Field::Any("value").default_empty(), Error);

    const Schema required_child{
        Field::Table("output", Schema{Field::Int("every")}).default_empty()};
    CHECK_THROWS_AS(Config({}, required_child), Error);

    // No empty table can choose a tagged branch, so reject this default at declaration time.
    CHECK_THROWS_WITH_AS(Field::Tagged("mode", "kind", {{"fast", Schema{}}}).default_empty(),
                         doctest::Contains("explicit default containing its discriminator"), Error);
}

TEST_CASE("Fixed array lengths cannot contradict outer length limits")
{
    // Impossible length combinations should fail without needing a concrete configuration value.
    CHECK_THROWS_WITH_AS(Schema{Field::Int("items").array(2).min_elements(3)}.validate(),
                         doctest::Contains("exact array length"), Error);
    CHECK_THROWS_WITH_AS(Schema{Field::Int("items").array(2).max_elements(1)}.validate(),
                         doctest::Contains("exact array length"), Error);
    CHECK_NOTHROW(Schema{Field::Int("items").array(2).min_elements(1).max_elements(3)}.validate());
}

TEST_CASE("Malformed tagged declarations fail before dispatch or introspection")
{
    // A terminating alternative does not make same-table recursive dispatch safe in another branch.
    auto cycle = std::make_shared<Schema>();
    const auto leaf =
        std::make_shared<Schema>(Schema{Field::String("kind").allowed_values({"end"})});
    cycle->tagged = TaggedTableType{"kind", {{"loop", cycle}, {"end", leaf}}};
    CHECK_THROWS_AS(cycle->validate(), Error);
    CHECK_THROWS_WITH_AS(cycle->known_names(), doctest::Contains("cycle"), Error);
    cycle->tagged.reset();  // Release the deliberately malformed shared ownership cycle.

    // Public declaration mutation bypasses factory checks; introspection must still diagnose it.
    Schema null_case;
    null_case.tagged = TaggedTableType{"kind", {{"empty", nullptr}}};
    CHECK_THROWS_WITH_AS(null_case.known_names(), doctest::Contains("non-null"), Error);
    CHECK_THROWS_AS(Type::tagged("kind", {{"", leaf}}), Error);

    // Low-level cases must explicitly declare a selector that agrees with their dispatch tag.
    Schema missing_selector;
    missing_selector.tagged = TaggedTableType{"kind", {{"case", std::make_shared<Schema>()}}};
    CHECK_THROWS_WITH_AS(missing_selector.validate(), doctest::Contains("discriminator"), Error);
    auto wrong_selector =
        std::make_shared<Schema>(Schema{Field::String("kind").allowed_values({"other"})});
    missing_selector.tagged->alternatives.at("case") = wrong_selector;
    CHECK_THROWS_AS(missing_selector.validate(), Error);
}

TEST_CASE("Fields retain labels and descriptions as schema metadata")
{
    auto field =
        Field::Int("steps").label("Simulation steps").description("Number of steps to execute.");

    REQUIRE(field.m_label.has_value());
    CHECK(*field.m_label == "Simulation steps");
    REQUIRE(field.m_description.has_value());
    CHECK(*field.m_description == "Number of steps to execute.");

    field.description(std::nullopt);
    CHECK_FALSE(field.m_description.has_value());
}

TEST_CASE("Schema constructs arrays and maps of structured values")
{
    const Schema schema{Field::Table("entries", Entry::schema()).array(),
                        Field::Map("named", Entry::schema())};
    const TableValue raw{
        {"entries", ArrayValue{TableValue{{"value", scalar(2)}}, TableValue{{"value", scalar(3)}}}},
        {"named", TableValue{{"first", TableValue{{"value", scalar(4)}}},
                             {"second", TableValue{{"value", scalar(5)}}}}}};

    const Config parameters(raw, schema);
    const auto entries = parameters.get<std::vector<Entry>>("entries");
    const auto named = parameters.get<std::unordered_map<std::string, Entry>>("named");

    REQUIRE(entries.size() == 2);
    CHECK(entries[0].value == 2);
    CHECK(entries[1].value == 3);
    CHECK(named.at("first").value == 4);
    CHECK(named.at("second").value == 5);
}

TEST_CASE("Schema rejects missing, unknown, and incorrectly typed values")
{
    const Schema schema{Field::Int("count")};

    CHECK_THROWS_AS(Config({}, schema), std::runtime_error);
    CHECK_THROWS_AS(Config({{"count", scalar(1)}, {"extra", scalar(true)}}, schema),
                    std::runtime_error);
    CHECK_THROWS_AS(Config({{"count", scalar(1.0)}}, schema), std::runtime_error);
}

TEST_CASE("Library failures use tiny_schema::Error")
{
    const Schema schema{Field::Int("count")};

    CHECK_THROWS_AS(Config({}, schema), Error);
    CHECK_THROWS_AS(read_value<int>(Value{Scalar{1.0}}, "count"), Error);
}

TEST_CASE("Nested errors have a convenient formatted report")
{
    try
    {
        try
        {
            throw Error("inner error");
        }
        catch (...)
        {
            std::throw_with_nested(Error("outer error"));
        }
    }
    catch (const Error& error)
    {
        CHECK(format_error(error) == "outer error\n  caused by: inner error");
    }

    const Schema child{Field::Int("count").min(1)};
    const Schema root{Field::Table("child", child)};
    const TableValue raw{{"child", TableValue{{"count", scalar(0)}}}};

    try
    {
        Config(raw, root, "root");
    }
    catch (const Error& error)
    {
        const auto report = format_error(error);
        CHECK(std::string{error.what()} == report);
        CHECK(report == "root.child.count: expected a value >= 1, got 0.");
        return;
    }

    FAIL("Expected validation to throw tiny_schema::Error");
}

TEST_CASE("Schema enforces scalar and array constraints")
{
    const Schema schema{
        Field::Float("bounded").min(0.0).max(1.0),
        Field::String("mode").allowed_values({Scalar{std::string{"a"}}, Scalar{std::string{"b"}}}),
        Field::Int("items").array().min_elements(2).max_elements(3)};

    const auto valid = TableValue{{"bounded", scalar(0.5)},
                                  {"mode", scalar(std::string{"a"})},
                                  {"items", ArrayValue{scalar(1), scalar(2)}}};
    CHECK_NOTHROW(Config(valid, schema));

    auto below = valid;
    below["bounded"] = scalar(-0.1);
    CHECK_THROWS_AS(Config(below, schema), std::runtime_error);

    auto disallowed = valid;
    disallowed["mode"] = scalar(std::string{"c"});
    CHECK_THROWS_AS(Config(disallowed, schema), std::runtime_error);

    auto too_short = valid;
    too_short["items"] = ArrayValue{scalar(1)};
    CHECK_THROWS_AS(Config(too_short, schema), std::runtime_error);
}

TEST_CASE("Schema rejects non-finite floating-point values")
{
    const Schema schema{Field::Float("value")};

    for (const double value :
         {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity()})
    {
        CAPTURE(value);
        CHECK_THROWS_AS(Config({{"value", scalar(value)}}, schema), std::runtime_error);
    }
}

TEST_CASE("Schema rejects duplicate fields")
{
    const Schema schema{Field::Int("duplicate"), Field::Int("duplicate")};

    CHECK_THROWS_AS(Config({}, schema, "root"), std::runtime_error);
}

TEST_CASE("Schema rejects constraints that do not apply to the parameter type")
{
    const Schema child{Field::Int("value")};

    CHECK_THROWS_AS(Field::Table("table", child).min(0), Error);
    CHECK_THROWS_AS(Field::Array("tables", child).allowed_values(std::vector<Scalar>{}), Error);
    CHECK_THROWS_AS(Field::Int("scalar").min_elements(1), Error);
}

TEST_CASE("Optional fields may be absent and remain visible when supplied")
{
    const Schema child{Field::Int("count")};
    const Schema schema{Field::Int("seed").optional(), Field::Int("defaulted").default_value(5),
                        Field::Table("child", child).optional()};

    const Config absent({}, schema);
    CHECK_FALSE(absent.contains("seed"));
    CHECK(absent.contains("defaulted"));
    CHECK(absent.get<int>("defaulted") == 5);
    CHECK_FALSE(absent.contains("child"));

    const Config present({{"seed", scalar(7)}, {"child", TableValue{{"count", scalar(2)}}}},
                         schema);
    CHECK(present.contains("seed"));
    CHECK(present.get<int>("seed") == 7);
    CHECK(present.get<Config>("child").get<int>("count") == 2);
}

TEST_CASE("Optional fields and defaults are mutually exclusive")
{
    auto optional = Field::Int("count").optional();
    CHECK_THROWS_WITH_AS(
        optional.default_value(5),
        "Field 'count' cannot be both optional and defaulted: a default already handles an "
        "absent key; use optional() to preserve absence instead",
        Error);
    CHECK_THROWS_AS(optional.default_value(std::optional<Value>{scalar(5)}), Error);
    CHECK_THROWS_AS(optional.default_value(Value{Null{}}), Error);
    CHECK_FALSE(optional.m_default_value.has_value());
    CHECK_NOTHROW(optional.default_value(std::nullopt));
    CHECK(optional.m_optional);

    auto defaulted = Field::Int("count").default_value(5);
    CHECK_THROWS_AS(defaulted.optional(), Error);
    CHECK_FALSE(defaulted.m_optional);
    CHECK_NOTHROW(defaulted.default_value(std::nullopt).optional());
    CHECK(defaulted.m_optional);
    CHECK_FALSE(defaulted.m_default_value.has_value());

    CHECK_THROWS_AS(Field::Int("values").array().optional().default_empty(), Error);
    CHECK_THROWS_AS(Field::Int("values").array().default_empty().optional(), Error);
    CHECK_THROWS_AS(Field::Table("table", Schema{}).optional().default_empty(), Error);
    CHECK_THROWS_AS(Field::Table("table", Schema{}).default_empty().optional(), Error);
}

TEST_CASE("Schema validation rejects optional defaults set through public members")
{
    Schema child{Field::Int("count").default_value(5)};
    child.fields.front().m_optional = true;
    const Schema schema{Field::Table("child", child)};
    CHECK_THROWS_WITH_AS(
        schema.validate(),
        doctest::Contains("Field 'child.count' cannot be both optional and defaulted"), Error);
    CHECK_THROWS_WITH_AS(
        Config({}, schema),
        doctest::Contains("Field 'child.count' cannot be both optional and defaulted"), Error);
}

TEST_CASE("Schema validators run on normalized nested tables")
{
    Schema range{Field::Int("start"), Field::Int("end")};
    range.add_validator(
        [](const Config& config)
        {
            const auto start = config.get<int>("start");
            const auto end = config.get<int>("end");
            if (start >= end)
                throw Error("Expected start to be less than end");
        });

    const Schema schema{Field::Table("range", range)};
    CHECK_NOTHROW(
        Config({{"range", TableValue{{"start", scalar(1)}, {"end", scalar(2)}}}}, schema, "root"));

    try
    {
        Config({{"range", TableValue{{"start", scalar(2)}, {"end", scalar(1)}}}}, schema, "root");
        FAIL("Expected the nested validator to reject the range");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()}.find("root.range") != std::string::npos);
        CHECK(std::string{error.what()}.find("start to be less than end") != std::string::npos);
    }
}

TEST_CASE("Schema validators use Config accessors without reapplying the schema")
{
    int child_calls = 0;
    int root_calls = 0;
    Schema child{Field::Int("count").default_value(2)};
    child.add_validator(
        [&](const Config& config)
        {
            ++child_calls;
            CHECK(config.get<int>("count") == 2);
        });
    Schema schema{Field::Int("limit").default_value(3), Field::Int("optional").optional(),
                  Field::Table("child", child)};
    schema.add_validator(
        [&](const Config& config)
        {
            ++root_calls;
            CHECK(child_calls == 1);
            CHECK(config.contains("limit"));
            CHECK_FALSE(config.contains("optional"));
            CHECK(config.get<int>("limit") == 3);
            CHECK(config.get<Config>("child").get<int>("count") == 2);
            CHECK(config.values().size() == 2);
        });
    schema.add_validator(
        [](const Config& config)
        { CHECK(config.get<Config>("child").get<int>("count") < config.get<int>("limit")); });

    const Config config({{"child", TableValue{}}}, schema, "root");
    CHECK(child_calls == 1);
    CHECK(root_calls == 1);
    CHECK(config.get<Config>("child").get<int>("count") == 2);
}

TEST_CASE("Unnamed fields constrain map values")
{
    const Schema schema{Field::Map("weights", Field::Float(no_name).min(0.0).max(1.0))};

    CHECK_NOTHROW(Config(
        {{"weights", TableValue{{"first", scalar(0.25)}, {"second", scalar(1.0)}}}}, schema));
    CHECK_THROWS_AS(Config({{"weights", TableValue{{"bad", scalar(-0.1)}}}}, schema), Error);
    CHECK_THROWS_AS(Field::Map("weights", Field::Float("value").min(0.0)), Error);
    CHECK_THROWS_AS(Config({}, Schema{Field::Float(no_name)}), Error);

    const Schema array_schema{Field::Array("values", Field::Float(no_name).min(0.0).max(1.0))};
    CHECK_NOTHROW(Config({{"values", ArrayValue{scalar(0.0), scalar(1.0)}}}, array_schema));
    CHECK_THROWS_AS(Config({{"values", ArrayValue{scalar(0.0), scalar(-0.1)}}}, array_schema),
                    Error);
    CHECK_THROWS_AS(Field::Array("values", Field::Float("value")), Error);
}

TEST_CASE("Schema validation catches invalid constraints and defaults")
{
    CHECK_THROWS_AS(Config({}, Schema{Field::String("name").min(0)}), Error);
    CHECK_THROWS_AS(Config({}, Schema{Field::Int("items").array().min_elements(-1)}), Error);
    CHECK_THROWS_AS(Config({}, Schema{Field::Int("items").array().min_elements(3).max_elements(2)}),
                    Error);
    CHECK_THROWS_AS(
        Config({{"count", scalar(2)}}, Schema{Field::Int("count").min(1).default_value(0)}), Error);
}

TEST_CASE("Copies of validated values do not share mutable containers")
{
    const Schema schema{Field::Table("child", {Field::Int("count")})};
    const Config config({{"child", TableValue{{"count", scalar(1)}}}}, schema);

    auto copied_values = config.values();
    copied_values.at("child").get<TableValue>().at("count") = scalar(2);
    CHECK(config.get<Config>("child").get<int>("count") == 1);

    auto copied_config = config;
    auto copied_config_values = copied_config.values();
    copied_config_values.at("child").get<TableValue>().at("count") = scalar(3);
    CHECK(config.get<Config>("child").get<int>("count") == 1);
}

TEST_CASE("Diagnostics list names and allowed values deterministically")
{
    try
    {
        Config({{"alpha", scalar(1)}, {"zeta", scalar(2)}, {"extra", scalar(true)}},
               Schema{Field::Int("zeta"), Field::Int("alpha")}, "root");
        FAIL("Expected the unknown field to be rejected");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()}.find("Known parameters are: [alpha, zeta]") !=
              std::string::npos);
    }

    try
    {
        Config({{"mode", scalar(std::string{"c"})}},
               Schema{Field::String("mode").allowed_values({"a", "b"})});
        FAIL("Expected the disallowed value to be rejected");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()}.find("expected one of [\"a\", \"b\"]") !=
              std::string::npos);
    }
}

TEST_CASE("Integral access checks the requested target range")
{
    CHECK(read_value<std::int8_t>(Scalar{127}, "value") == 127);
    CHECK_THROWS_AS(read_value<std::int8_t>(Scalar{128}, "value"), std::runtime_error);
    CHECK_THROWS_AS(read_value<unsigned>(Scalar{-1}, "value"), std::runtime_error);
}

TEST_CASE("Signed 64-bit integers preserve defaults, constraints, and typed extraction")
{
    static_assert(std::is_same_v<IntKind::value_t, std::int64_t>);
    static_assert(std::is_same_v<tiny_schema::detail::KindOf_t<int>, IntKind>);
    static_assert(std::is_same_v<tiny_schema::detail::KindOf_t<std::int64_t>, IntKind>);
    CHECK(std::holds_alternative<std::int64_t>(Scalar{42}));
    CHECK(std::holds_alternative<bool>(Scalar{true}));

    constexpr std::int64_t large = INT64_C(5000000000);
    const auto high = std::numeric_limits<std::int64_t>::max();
    const auto low = std::numeric_limits<std::int64_t>::min();
    const Schema schema{Field::Int("count").min(large).max(high).default_value(large),
                        Field::Int("choice").allowed_values({low, high}).default_value(high),
                        Field::Array("levels", Field::Int(no_name).min(large)),
                        Field::Map("seeds", Field::Int(no_name).min(0))};
    const Config config(
        make_table({{"levels", std::vector<std::int64_t>{large, high}},
                    {"seeds", std::map<std::string, std::int64_t>{{"first", high}}}}),
        schema);

    CHECK(config.get<std::int64_t>("count") == large);
    CHECK(config.get<std::int64_t>("choice") == high);
    CHECK(config.get<std::vector<std::int64_t>>("levels") ==
          std::vector<std::int64_t>{large, high});
    CHECK(config.get<std::unordered_map<std::string, std::uint64_t>>("seeds").at("first") ==
          static_cast<std::uint64_t>(high));
    CHECK_THROWS_AS(config.get<std::int32_t>("count"), Error);
    CHECK_THROWS_AS(config.get<std::vector<std::int32_t>>("levels"), Error);
    CHECK_THROWS_AS((config.get<std::unordered_map<std::string, std::uint32_t>>("seeds")), Error);
    CHECK_THROWS_AS(config.get<double>("count"), Error);

    auto invalid = config.values();
    invalid.at("count") = to_value(large - 1);
    CHECK_THROWS_AS(Config(invalid, schema), Error);
    invalid = config.values();
    invalid.at("choice") = to_value(large);
    CHECK_THROWS_AS(Config(invalid, schema), Error);
    invalid = config.values();
    invalid.at("levels").get<ArrayValue>()[0] = to_value(large - 1);
    CHECK_THROWS_AS(Config(invalid, schema), Error);
    invalid = config.values();
    invalid.at("seeds").get<TableValue>().at("first") = to_value(-1);
    CHECK_THROWS_AS(Config(invalid, schema), Error);
}

TEST_CASE("Integer conversion rejects overflow without changing scalar types")
{
    const auto low = std::numeric_limits<std::int64_t>::min();
    const auto high = std::numeric_limits<std::int64_t>::max();
    CHECK(read_value<std::int64_t>(to_value(low), "value") == low);
    CHECK(read_value<std::int64_t>(to_value(high), "value") == high);
    CHECK(read_value<std::int64_t>(to_value(static_cast<std::uint64_t>(high)), "value") == high);
    CHECK(read_value<std::uint64_t>(to_value(0), "value") == 0);
    CHECK_THROWS_AS(to_value(static_cast<std::uint64_t>(high) + 1), Error);
    CHECK_THROWS_AS(to_value(std::numeric_limits<std::uint64_t>::max()), Error);
    CHECK_THROWS_AS(read_value<std::uint64_t>(to_value(low), "value"), Error);
    CHECK_THROWS_AS(read_value<bool>(to_value(1), "value"), Error);
    CHECK_THROWS_AS(read_value<std::int64_t>(to_value(true), "value"), Error);

    for (const int value : {std::numeric_limits<int>::min(), 0, std::numeric_limits<int>::max()})
        CHECK(read_value<int>(to_value(value), "value") == value);
    CHECK_THROWS_AS(read_value<std::int32_t>(to_value(INT64_C(2147483648)), "value"), Error);
    CHECK_THROWS_AS(read_value<std::int32_t>(to_value(INT64_C(-2147483649)), "value"), Error);
}

TEST_CASE("Nested validation failures propagate through table schemas")
{
    const Schema child{Field::Int("count").min(1)};
    const Schema root{Field::Table("child", child)};
    const TableValue raw{{"child", TableValue{{"count", scalar(0)}}}};

    CHECK_THROWS_AS(Config(raw, root, "root"), std::runtime_error);
}

TEST_CASE("Tagged tables select payload schemas and insert defaults")
{
    const auto schema = Schema{
        Field::Tagged("surface", "kind",
                      std::unordered_map<std::string, Schema>{
                          {"none", Schema{}},
                          {"constant", Schema{Field::Float("value").tensor({2, 2})}},
                          {"polynomial", Schema{Field::Float("coefficient").default_value(1.0)}}})};

    const auto raw = make_table(
        {{"surface",
          make_table({{"kind", "constant"},
                      {"value", std::array{std::array{1.0, 2.0}, std::array{3.0, 4.0}}}})}});
    const Config config(raw, schema);
    const auto surface = config.get<Config>("surface");
    CHECK(surface.get<std::string>("kind") == "constant");
    CHECK(surface.get<Tensor<double, 2>>("value").data() ==
          std::vector<double>{1.0, 2.0, 3.0, 4.0});

    const auto with_default = make_table({{"surface", make_table({{"kind", "polynomial"}})}});
    CHECK(Config(with_default, schema).get<Config>("surface").get<double>("coefficient") ==
          doctest::Approx(1.0));

    CHECK_THROWS_AS(
        Config(make_table({{"surface", make_table({{"kind", "constant"},
                                                   {"value", std::array{std::array{1.0, 2.0},
                                                                        std::array{3.0, 4.0},
                                                                        std::array{5.0, 6.0}}}})}}),
               schema),
        Error);
}

TEST_CASE("with_values creates a validated config using the destination schema")
{
    const Schema payload{Field::Int("i"), Field::Int("j"), Field::Int("k")};
    const Config frame(make_table({{"i", 0}, {"j", 1}, {"k", 2}}), payload);
    auto destination = Schema::Tagged(
        "kind", {{"three_atom",
                  Schema{Field::Int("i").min(0), Field::Int("j").min(0), Field::Int("k").min(0),
                         Field::String("label").default_value("frame")}}});
    int calls = 0;
    destination.add_validator(
        [&](const Config& config)
        {
            ++calls;
            if (config.get<int>("i") == config.get<int>("j"))
                throw Error("Frame indices must differ");
        });
    const auto tagged = frame.with_values({{"kind", "three_atom"}}, destination);
    CHECK(calls == 1);
    CHECK(tagged.get<std::string>("kind") == "three_atom");
    CHECK(tagged.get<std::string>("label") == "frame");
    CHECK(tagged.get<int>("k") == 2);
    CHECK_FALSE(frame.contains("kind"));
    CHECK_FALSE(frame.contains("label"));

    const TableValue additions = make_table({{"i", 3}});
    const auto updated = tagged.with_values(additions, destination);
    CHECK(updated.get<int>("i") == 3);
    CHECK(tagged.get<int>("i") == 0);
    CHECK_THROWS_AS(tagged.with_values({{"i", -1}}, destination), Error);
    CHECK_THROWS_AS(tagged.with_values({{"i", "wrong"}}, destination), Error);
    CHECK_THROWS_AS(tagged.with_values({{"i", 1}}, destination), Error);
    CHECK_THROWS_AS(tagged.with_values({{"unknown", 1}}, destination), Error);
    CHECK_THROWS_AS(tagged.with_values({{"kind", "unknown"}}, destination), Error);
    CHECK_THROWS_AS(frame.with_values({}, destination), Error);
    CHECK_THROWS_AS(tagged.with_values({}, payload), Error);
    CHECK(tagged.get<int>("i") == 0);
    CHECK(tagged.with_values({}, destination).get<int>("j") == 1);
}

TEST_CASE("with_values replaces nested values rather than recursively merging them")
{
    const Schema schema{Field::Table(
        "child", {Field::Int("count").default_value(5), Field::Int("other").default_value(6)})};
    const Config original(make_table({{"child", make_table({{"count", 1}, {"other", 2}})}}),
                          schema);
    auto additions = make_table({{"child", make_table({{"count", 3}})}});
    const auto updated = original.with_values(additions, schema);
    additions.at("child").get<TableValue>().at("count") = to_value(99);
    CHECK(updated.get<Config>("child").get<int>("count") == 3);
    CHECK(updated.get<Config>("child").get<int>("other") == 6);
    CHECK(original.get<Config>("child").get<int>("count") == 1);
    CHECK(original.get<Config>("child").get<int>("other") == 2);
    CHECK_THROWS_AS(original.with_values({{"child", 1}}, schema), Error);
}

TEST_CASE("Root tagged schemas select and validate the current table")
{
    const auto schema = Schema::Tagged(
        "kind", {{"none", Schema{}},
                 {"three_atom", Schema{Field::Int("i").min(0), Field::Int("j").min(0),
                                       Field::Int("k").min(0).default_value(2)}}});
    const auto raw = make_table({{"kind", "three_atom"}, {"i", 0}, {"j", 1}});
    const Config config(raw, schema, "frame");
    CHECK(config.get<std::string>("kind") == "three_atom");
    CHECK(config.get<int>("k") == 2);
    CHECK(config.values().size() == 4);
    CHECK_FALSE(raw.contains("k"));
    CHECK(Config(make_table({{"kind", "none"}}), schema).values().size() == 1);
    CHECK(schema.known_names().contains("kind"));
    CHECK(schema.known_names().contains("i"));

    CHECK_THROWS_AS(Config({}, schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", 1}}), schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", std::vector<int>{1}}}), schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", "unknown"}}), schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", "three_atom"}, {"i", 0}}), schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", "none"}, {"i", 0}}), schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", "three_atom"}, {"i", -1}, {"j", 1}}), schema),
                    Error);
    try
    {
        Config(make_table({{"kind", "unknown"}}), schema, "frame");
        FAIL("Expected an unknown tag error");
    }
    catch (const Error& error)
    {
        const std::string message = error.what();
        CHECK(message.find("frame") != std::string::npos);
        CHECK(message.find("none, three_atom") != std::string::npos);
    }
}

TEST_CASE("Root tagged schemas preserve variant rules and validator order")
{
    std::vector<std::string> calls;
    Schema selected{Field::Int("value").default_value(2)};
    selected.add_validator(
        [&](const Config& config)
        {
            calls.push_back("variant");
            CHECK(config.get<std::string>("kind") == "selected");
            CHECK(config.get<int>("value") == 2);
        });
    Schema other;
    other.add_validator([](const Config&) { FAIL("Unselected validator ran"); });
    auto schema = Schema::Tagged("kind", {{"selected", selected}, {"other", other}});
    schema.add_validator(
        [&](const Config& config)
        {
            calls.push_back("root");
            CHECK(config.get<int>("value") == 2);
        });
    CHECK_NOTHROW(Config(make_table({{"kind", "selected"}}), schema));
    CHECK(calls == std::vector<std::string>{"variant", "root"});

    Schema open;
    open.allow_extra_entries = true;
    open.extra_entry_type = Type::single(IntKind{});
    const auto open_schema = Schema::Tagged("kind", {{"open", open}});
    CHECK_NOTHROW(Config(make_table({{"kind", "open"}, {"extra", 3}}), open_schema));
    CHECK_THROWS_AS(Config(make_table({{"kind", "open"}, {"extra", "wrong"}}), open_schema), Error);

    auto failing = Schema::Tagged("kind", {{"none", Schema{}}});
    failing.add_validator([](const Config&) { throw Error("Rejected frame"); });
    try
    {
        Config(make_table({{"kind", "none"}}), failing, "frame");
        FAIL("Expected the root validator to run");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()}.find("frame") != std::string::npos);
        CHECK(std::string{error.what()}.find("Rejected frame") != std::string::npos);
    }
}

TEST_CASE("Tagged schemas embed in tables arrays and maps")
{
    const auto variant =
        Schema::Tagged("kind", {{"point", Schema{Field::Int("index").min(0).default_value(3)}}});
    const auto point = make_table({{"kind", "point"}});
    const Schema schema{Field::Table("frame", variant), Field::Table("frames", variant).array(),
                        Field::Map("named", variant)};
    const Config config(make_table({{"frame", point},
                                    {"frames", std::vector{point}},
                                    {"named", make_table({{"first", point}})}}),
                        schema);
    CHECK(config.get<Config>("frame").get<int>("index") == 3);
    CHECK(config.get<Config>("named").get<Config>("first").get<int>("index") == 3);
    CHECK(read_value<int>(config.at("frames").get<ArrayValue>()[0].get<TableValue>().at("index"),
                          "index") == 3);
    const Schema array_schema{Field::Table("frames", variant).array()};
    try
    {
        Config(make_table({{"frames", std::vector{make_table({{"kind", "bad"}})}}}), array_schema,
               "input");
        FAIL("Expected an invalid array tag");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()}.find("input.frames[0]") != std::string::npos);
    }
}

TEST_CASE("Tagged schemas add cases with defaults and validators")
{
    auto schema = Schema::Tagged("kind", {{"none", Schema{}}});
    int calls = 0;
    Schema sum{Field::Int("value").min(0).default_value(2)};
    sum.add_validator(
        [&](const Config& config)
        {
            ++calls;
            CHECK(config.get<std::string>("kind") == "sum");
            if (config.get<int>("value") > 5)
                throw Error("Sum is too large");
        });
    CHECK(&schema.add_case("sum", sum).add_case("other", Schema{}) == &schema);
    const Config config(make_table({{"kind", "sum"}}), schema);
    CHECK(config.get<int>("value") == 2);
    CHECK(calls == 1);
    CHECK_NOTHROW(Config(make_table({{"kind", "none"}}), schema));
    CHECK_NOTHROW(Config(make_table({{"kind", "other"}}), schema));
    CHECK_THROWS_AS(Config(make_table({{"kind", "sum"}, {"value", -1}}), schema), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", "sum"}, {"value", 6}}), schema), Error);
    CHECK(schema.known_names().contains("value"));

    auto copy = schema;
    copy.add_case("copy_only", Schema{});
    CHECK_NOTHROW(Config(make_table({{"kind", "copy_only"}}), copy));
    CHECK_THROWS_AS(Config(make_table({{"kind", "copy_only"}}), schema), Error);
    const Schema parent{Field::Table("child", schema)};
    CHECK(Config(make_table({{"child", make_table({{"kind", "sum"}})}}), parent)
              .get<Config>("child")
              .get<int>("value") == 2);
}

TEST_CASE("add_case rejects invalid registrations without changing the schema")
{
    Schema ordinary{Field::Int("value")};
    CHECK_THROWS_AS(ordinary.add_case("sum", Schema{}), Error);
    CHECK_NOTHROW(Config(make_table({{"value", 1}}), ordinary));
    auto schema = Schema::Tagged("kind", {{"sum", Schema{Field::Int("value")}}});
    CHECK_THROWS_AS(schema.add_case("sum", Schema{}), Error);
    CHECK_THROWS_AS(schema.add_case("", Schema{}), Error);
    CHECK_THROWS_AS(schema.add_case("bad", Schema{Field::String("kind")}), Error);
    CHECK_THROWS_AS(schema.add_case("nested", Schema::Tagged("type", {{"none", Schema{}}})), Error);
    CHECK(schema.tagged->alternatives.size() == 1);
    CHECK_NOTHROW(Config(make_table({{"kind", "sum"}, {"value", 1}}), schema));
    CHECK_THROWS_AS(Config(make_table({{"kind", "sum"}}), schema), Error);
}

TEST_CASE("Root tagged schema definitions reject invalid alternatives")
{
    CHECK_THROWS_AS(Schema::Tagged("", {{"none", Schema{}}}), Error);
    CHECK_THROWS_AS(Schema::Tagged("kind", {}), Error);
    CHECK_THROWS_AS(Schema::Tagged("kind", {{"", Schema{}}}), Error);
    CHECK_THROWS_AS(Schema::Tagged("kind", {{"none", Schema{Field::String("kind")}}}), Error);
    const auto invalid = Schema::Tagged(
        "kind", {{"none", Schema{}}, {"bad", Schema{Field::Int("n"), Field::Int("n")}}});
    CHECK_THROWS_AS(invalid.validate(), Error);
    CHECK_THROWS_AS(Config(make_table({{"kind", "none"}}), invalid), Error);
    auto mixed = Schema::Tagged("kind", {{"none", Schema{}}});
    mixed.fields.push_back(Field::Int("extra"));
    CHECK_THROWS_AS(mixed.validate(), Error);
    auto open = Schema::Tagged("kind", {{"none", Schema{}}});
    open.allow_extra_entries = true;
    CHECK_THROWS_AS(open.validate(), Error);
    CHECK_THROWS_AS(
        Schema::Tagged("outer", {{"nested", Schema::Tagged("kind", {{"none", Schema{}}})}}), Error);
}

TEST_CASE("Value helpers construct tables and nested scalar arrays")
{
    const auto table = make_table_value({{"kind", "constant"}});
    REQUIRE(table.holds<TableValue>());
    CHECK(read_value<std::string>(table.get<TableValue>().at("kind"), "kind") == "constant");

    const auto matrix = to_value(std::vector<std::vector<int>>{{0, 1, 2}, {3, 4, 5}});
    CHECK(read_value<std::vector<std::vector<int>>>(matrix, "exponents") ==
          std::vector<std::vector<int>>{{0, 1, 2}, {3, 4, 5}});
    const auto tensor = read_value<Tensor<int, 2>>(matrix, "exponents");
    CHECK(tensor.shape() == std::array<std::size_t, 2>{2, 3});
    CHECK(tensor(1, 2) == 5);
    CHECK_THROWS_AS(
        read_value<std::vector<std::vector<int>>>(to_value(std::vector<int>{0, 1}), "exponents"),
        Error);
}

TEST_CASE("Config provides rectangular tensor access")
{
    const Schema schema{Field::Int("grid").tensor({Extent::Dynamic, 2, 2})};
    const auto raw =
        make_table({{"grid", std::vector<std::vector<std::vector<int>>>{
                                 {{1, 2}, {3, 4}}, {{5, 6}, {7, 8}}, {{9, 10}, {11, 12}}}}});
    const Config config(raw, schema);

    const auto grid = config.get<Tensor<int, 3>>("grid");
    CHECK(grid.shape() == std::array<std::size_t, 3>{3, 2, 2});
    CHECK(grid(0, 0, 0) == 1);
    CHECK(grid(1, 0, 1) == 6);
    CHECK(grid(2, 1, 1) == 12);
    CHECK(grid.data() == std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12});
    CHECK_THROWS_AS(grid(3, 0, 0), Error);
    CHECK_THROWS_AS(grid(-1, 0, 0), Error);
    CHECK_THROWS_AS((config.get<Tensor<int, 2>>("grid")), Error);

    const auto jagged_raw =
        make_table({{"grid", std::vector<std::vector<std::vector<int>>>{{{1, 2}}, {{3}}}}});
    CHECK_THROWS_AS(Config(jagged_raw, schema), Error);

    const auto mixed_raw =
        make_table({{"grid", to_value(std::vector<Value>{Value{Scalar{std::int64_t{1}}},
                                                         Value{Scalar{std::int64_t{2}}},
                                                         Value{Scalar{std::string{"bla"}}}})}});
    const Schema vector_schema{Field::Int("grid").tensor({Extent::Dynamic})};
    CHECK_THROWS_AS(Config(mixed_raw, vector_schema), Error);
}

TEST_CASE("Tensor serialization follows logical shape and element strides")
{
    const std::array<std::size_t, 2> shape{2, 3};
    const int contiguous[]{1, 2, 3, 4, 5, 6};
    const auto value = make_tensor(std::span{contiguous}, shape);
    CHECK(read_value<std::vector<std::vector<int>>>(value, "matrix") ==
          std::vector<std::vector<int>>{{1, 2, 3}, {4, 5, 6}});

    int padded[]{0, 1, 2, 3, -1, 4, 5, 6, -1};
    const auto strided =
        make_tensor(std::span{padded}.subspan(1), shape, std::array<std::size_t, 2>{4, 1});
    padded[1] = 99;
    CHECK(read_value<std::vector<std::vector<int>>>(strided, "matrix") ==
          std::vector<std::vector<int>>{{1, 2, 3}, {4, 5, 6}});
    CHECK(read_value<std::vector<std::vector<int>>>(
              make_tensor(std::span{contiguous}, std::array<std::size_t, 2>{3, 2},
                          std::array<std::size_t, 2>{1, 3}),
              "transpose") == std::vector<std::vector<int>>{{1, 4}, {2, 5}, {3, 6}});
    CHECK(read_value<std::vector<std::vector<int>>>(
              make_tensor(std::span{contiguous}, shape, std::array<std::size_t, 2>{0, 1}),
              "broadcast") == std::vector<std::vector<int>>{{1, 2, 3}, {1, 2, 3}});
    const auto cube = make_tensor(std::span{contiguous}, std::array<std::size_t, 3>{1, 2, 3});
    CHECK(read_value<Tensor<int, 3>>(cube, "cube").data() == std::vector<int>{1, 2, 3, 4, 5, 6});
    CHECK(read_value<std::vector<int>>(
              make_tensor(std::span{contiguous}, std::array<std::size_t, 1>{3},
                          std::array<std::size_t, 1>{2}),
              "stride") == std::vector<int>{1, 3, 5});
}

TEST_CASE("Tensor serialization checks buffer bounds and arithmetic")
{
    const int data[]{1, 2, 3};
    const std::array<std::size_t, 2> shape{2, 2};
    CHECK_THROWS_AS(make_tensor(std::span{data}, shape), Error);
    CHECK_THROWS_AS(make_tensor(std::span{data}, shape, std::array<std::size_t, 2>{3, 1}), Error);
    CHECK_THROWS_AS(make_tensor(std::span<const int>{}, shape), Error);
    const auto maximum = std::numeric_limits<std::size_t>::max();
    CHECK_THROWS_AS(make_tensor(std::span{data}, std::array<std::size_t, 2>{maximum, 2}), Error);
    CHECK_THROWS_AS(make_tensor(std::span{data}, shape, std::array<std::size_t, 2>{maximum, 1}),
                    Error);
    CHECK_THROWS_AS(make_tensor(std::span{data}, std::array<std::size_t, 1>{3},
                                std::array<std::size_t, 1>{maximum}),
                    Error);
    const auto empty = make_tensor(std::span<const int>{}, std::array<std::size_t, 2>{2, 0},
                                   std::array<std::size_t, 2>{maximum, maximum});
    CHECK(read_value<std::vector<std::vector<int>>>(empty, "empty") ==
          std::vector<std::vector<int>>{{}, {}});
    CHECK(make_tensor(std::span<const int>{}, std::array<std::size_t, 2>{0, 3})
              .get<ArrayValue>()
              .empty());
}

TEST_CASE("Tensor callbacks visit logical indices once in row-major order")
{
    const std::array<std::size_t, 3> shape{2, 2, 3};
    // Separate allocations need not form a contiguous scalar buffer.
    const std::vector<std::vector<int>> source{{1, 2, 3, 4, 5, 6}, {7, 8, 9, 10, 11, 12}};
    std::vector<std::array<std::size_t, 3>> visited;
    const auto value = make_tensor(shape,
                                   [&](const std::array<std::size_t, 3>& indices)
                                   {
                                       visited.push_back(indices);
                                       return source[indices[0]][indices[1] * 3 + indices[2]];
                                   });
    REQUIRE(visited.size() == 12);
    for (std::size_t i = 0; i < visited.size(); ++i)
        CHECK(visited[i] == std::array<std::size_t, 3>{i / 6, (i / 3) % 2, i % 3});
    const int contiguous[]{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    const auto expected =
        read_value<Tensor<int, 3>>(make_tensor(std::span{contiguous}, shape), "expected");
    const auto actual = read_value<Tensor<int, 3>>(value, "actual");
    CHECK(actual.shape() == expected.shape());
    CHECK(actual.data() == expected.data());
}

TEST_CASE("Tensor callbacks preserve empty dimensions without reading scalars")
{
    int calls = 0;
    auto getter = [&](const auto&) { return ++calls; };
    for (const auto shape : {std::array<std::size_t, 2>{0, 3}, {2, 0}})
    {
        const auto actual = make_tensor(shape, getter);
        const auto expected = make_tensor(std::span<const int>{}, shape);
        CHECK(read_value<std::vector<std::vector<int>>>(actual, "actual") ==
              read_value<std::vector<std::vector<int>>>(expected, "expected"));
    }
    const auto middle = make_tensor(std::array<std::size_t, 3>{2, 0, 3}, getter);
    REQUIRE(middle.get<ArrayValue>().size() == 2);
    CHECK(middle.get<ArrayValue>()[0].get<ArrayValue>().empty());
    CHECK(middle.get<ArrayValue>()[1].get<ArrayValue>().empty());
    CHECK(calls == 0);
    CHECK_THROWS_AS(
        make_tensor(std::array<std::size_t, 2>{std::numeric_limits<std::size_t>::max(), 2}, getter),
        Error);
    CHECK(calls == 0);
}

TEST_CASE("Tensor callbacks support move-only state and ordinary scalar conversion")
{
    auto getter = [calls = std::make_unique<int>(0)](const auto&) mutable
    { return static_cast<float>(++*calls) / 2; };
    const std::array<std::size_t, 1> shape{2};
    CHECK(read_value<std::vector<double>>(make_tensor(shape, getter), "values") ==
          std::vector<double>{0.5, 1.0});
    CHECK(read_value<std::vector<double>>(make_tensor(shape, std::move(getter)), "values") ==
          std::vector<double>{1.5, 2.0});
    CHECK(read_value<std::vector<std::string>>(
              make_tensor(shape, [](const auto&) { return "text"; }), "strings") ==
          std::vector<std::string>{"text", "text"});
    CHECK_THROWS_AS(
        make_tensor(shape, [](const auto&) { return std::numeric_limits<std::uint64_t>::max(); }),
        Error);
}

TEST_CASE("Owning tensors serialize through ordinary value conversion")
{
    const Tensor<int, 2> tensor({2, 2}, {1, 2, 3, 4});
    const auto restored = read_value<Tensor<int, 2>>(to_value(tensor), "tensor");
    CHECK(restored.shape() == tensor.shape());
    CHECK(restored.data() == tensor.data());
    const auto table = make_table({{"tensor", tensor}, {"batch", std::vector{tensor}}});
    CHECK(read_value<Tensor<int, 2>>(table.at("tensor"), "tensor").data() == tensor.data());
    CHECK(read_value<Tensor<int, 3>>(table.at("batch"), "batch").shape() ==
          std::array<std::size_t, 3>{1, 2, 2});
    const Tensor<bool, 1> flags({2}, {true, false});
    CHECK(read_value<std::vector<bool>>(to_value(flags), "flags") ==
          std::vector<bool>{true, false});
    CHECK_THROWS_AS(to_value(Tensor<int, 2>({2, 2}, {1, 2, 3})), Error);
    CHECK_THROWS_AS(to_value(Tensor<int, 1>({1}, {1, 2})), Error);
}

TEST_CASE("Array callbacks serialize each index in order")
{
    const std::vector<int> source{3, 5, 8};
    std::vector<std::size_t> visited;
    const auto value = make_array(source.size(),
                                  [&](std::size_t index) -> const int&
                                  {
                                      visited.push_back(index);
                                      return source[index];
                                  });
    CHECK(visited == std::vector<std::size_t>{0, 1, 2});
    CHECK(read_value<std::vector<int>>(value, "array") ==
          read_value<std::vector<int>>(to_value(source), "source"));
    const auto nested =
        make_array(2, [](std::size_t index) { return std::vector<std::size_t>{index, index + 1}; });
    CHECK(read_value<std::vector<std::vector<int>>>(nested, "nested") ==
          std::vector<std::vector<int>>{{0, 1}, {1, 2}});
    const auto tables =
        make_array(2, [](std::size_t index) { return make_table({{"index", index}}); });
    CHECK(read_value<int>(tables.get<ArrayValue>()[1].get<TableValue>().at("index"), "index") == 1);
}

TEST_CASE("Array callbacks support move-only state and skip empty arrays")
{
    auto getter = [calls = std::make_unique<int>(0)](std::size_t) mutable { return ++*calls; };
    CHECK(make_array(0, getter).get<ArrayValue>().empty());
    CHECK(read_value<std::vector<int>>(make_array(2, getter), "array") == std::vector<int>{1, 2});
    CHECK(read_value<std::vector<int>>(make_array(2, std::move(getter)), "array") ==
          std::vector<int>{3, 4});
    CHECK_THROWS_AS(
        make_array(1, [](std::size_t) { return std::numeric_limits<std::uint64_t>::max(); }),
        Error);
    CHECK_THROWS_AS(
        make_array(1, [](std::size_t) -> int { throw std::runtime_error("read failed"); }),
        std::runtime_error);
}

TEST_CASE("Value helpers copy spans with fixed and dynamic extents")
{
    int source[]{1, 2, 3, 4};
    const auto fixed = to_value(std::span{source});
    const auto slice = to_value(std::span{source}.subspan(1, 2));
    const auto pointers = to_value(std::span{source + 1, std::size_t{2}});
    const auto readonly = to_value(std::span<const int, 4>{source});
    source[1] = 9;

    CHECK(read_value<std::vector<int>>(fixed, "fixed") == std::vector<int>{1, 2, 3, 4});
    CHECK(read_value<std::vector<int>>(slice, "slice") == std::vector<int>{2, 3});
    CHECK(read_value<std::vector<int>>(pointers, "pointers") == std::vector<int>{2, 3});
    CHECK(read_value<std::vector<int>>(readonly, "readonly") == std::vector<int>{1, 2, 3, 4});
    CHECK(to_value(std::span<const int>{}).get<ArrayValue>().empty());
    CHECK(to_value(std::span<int, 0>{}).get<ArrayValue>().empty());

    const std::vector<std::span<const int>> rows{std::span{source}.first(2),
                                                 std::span{source}.last(2)};
    CHECK(read_value<std::vector<std::vector<int>>>(to_value(rows), "rows") ==
          std::vector<std::vector<int>>{{1, 9}, {3, 4}});
    const std::array<std::vector<int>, 2> nested{{{1, 2}, {3, 4}}};
    CHECK(read_value<std::vector<std::vector<int>>>(to_value(std::span{nested}), "nested") ==
          std::vector<std::vector<int>>{{1, 2}, {3, 4}});
}

TEST_CASE("Value helpers serialize objects and configs inside arrays and maps")
{
    const Schema child_schema{Field::Int("count").default_value(5)};
    const Config child({}, child_schema);
    const std::vector<Entry> entries{{2}, {3}};
    const std::array<Entry, 2> fixed{{{4}, {5}}};
    const std::map<std::string, Entry, std::greater<>> ordered{{"first", {6}}};
    const std::unordered_map<std::string, Entry> named{{"second", {7}}};
    const auto raw = make_table({{"entry", Entry{1}},
                                 {"child", child},
                                 {"entries", entries},
                                 {"fixed", fixed},
                                 {"ordered", ordered},
                                 {"named", named}});

    const Config config(
        raw, Schema{Field::Table("entry", Entry::schema()), Field::Table("child", child_schema),
                    Field::Table("entries", Entry::schema()).array(),
                    Field::Table("fixed", Entry::schema()).array(),
                    Field::Map("ordered", Entry::schema()), Field::Map("named", Entry::schema())});

    CHECK(config.get<Entry>("entry").value == 1);
    CHECK(config.get<Config>("child").get<int>("count") == 5);
    const auto restored_entries = config.get<std::vector<Entry>>("entries");
    REQUIRE(restored_entries.size() == 2);
    CHECK(restored_entries[0].value == 2);
    CHECK(restored_entries[1].value == 3);
    const auto restored_fixed = config.get<std::vector<Entry>>("fixed");
    REQUIRE(restored_fixed.size() == 2);
    CHECK(restored_fixed[0].value == 4);
    CHECK(restored_fixed[1].value == 5);
    CHECK(config.get<std::unordered_map<std::string, Entry>>("ordered").at("first").value == 6);
    CHECK(config.get<std::unordered_map<std::string, Entry>>("named").at("second").value == 7);

    auto exported = to_value(config);
    exported.get<TableValue>().at("child").get<TableValue>().at("count") = to_value(9);
    CHECK(config.get<Config>("child").get<int>("count") == 5);
    CHECK(child.get<int>("count") == 5);
}

TEST_CASE("Value helpers convert mixed nested containers and preserve empty shapes")
{
    const std::vector<std::map<std::string, std::array<Entry, 2>>> groups{{{"pair", {{{1}, {2}}}}}};
    const auto grouped = to_value(groups);
    const auto& pair = grouped.get<ArrayValue>().at(0).get<TableValue>().at("pair");
    REQUIRE(pair.get<ArrayValue>().size() == 2);
    CHECK(read_value<int>(pair.get<ArrayValue>()[0].get<TableValue>().at("value"), "value") == 1);
    CHECK(read_value<int>(pair.get<ArrayValue>()[1].get<TableValue>().at("value"), "value") == 2);

    const std::array<std::unordered_map<std::string, std::vector<int>>, 2> rows{
        std::unordered_map<std::string, std::vector<int>>{{"values", {3, 4}}},
        std::unordered_map<std::string, std::vector<int>>{{"values", {}}}};
    const auto row_values = to_value(rows);
    CHECK(read_value<std::vector<int>>(
              row_values.get<ArrayValue>()[0].get<TableValue>().at("values"), "values") ==
          std::vector<int>{3, 4});
    CHECK(row_values.get<ArrayValue>()[1].get<TableValue>().at("values").get<ArrayValue>().empty());

    const auto matrix = to_value(std::vector<std::array<int, 2>>{{1, 2}, {3, 4}});
    CHECK(read_value<std::vector<std::vector<int>>>(matrix, "matrix") ==
          std::vector<std::vector<int>>{{1, 2}, {3, 4}});

    const auto configs = to_value(std::vector<Config>{Entry{5}.to_config()});
    CHECK(read_value<int>(configs.get<ArrayValue>()[0].get<TableValue>().at("value"), "value") ==
          5);
    CHECK(to_value(std::map<std::string, Entry>{}).get<TableValue>().empty());
    CHECK(to_value(std::unordered_map<std::string, Entry>{}).get<TableValue>().empty());
}

TEST_CASE("Recursive serialization preserves validation and integer range checks")
{
    CHECK_THROWS_AS(to_value(Entry{0}), Error);
    CHECK_THROWS_AS(to_value(std::vector<Entry>{{1}, {0}}), Error);
    const std::map<std::string, std::vector<Entry>> invalid{{"entries", {{1}, {0}}}};
    CHECK_THROWS_AS(make_table({{"group", invalid}}), Error);
    const std::unordered_map<std::string, unsigned long long> too_large{
        {"value", std::numeric_limits<unsigned long long>::max()}};
    CHECK_THROWS_AS(to_value(too_large), Error);
}

TEST_CASE("Float maps reject non-finite scalar and array entries")
{
    const auto float_type = Type::single(FloatKind{});
    const Schema scalar_map{Field::Map("weights", float_type)};
    const Schema array_map{Field::Map("weights", Type::array(float_type))};

    CHECK_NOTHROW(Config(
        {{"weights", TableValue{{"first", scalar(-1.5)}, {"second", scalar(0.0)}}}}, scalar_map));
    CHECK_NOTHROW(Config({{"weights", TableValue{{"first", ArrayValue{scalar(1.0)}}}}}, array_map));

    for (double value :
         {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
          -std::numeric_limits<double>::infinity()})
    {
        CAPTURE(value);
        CHECK_THROWS_AS(Config({{"weights", TableValue{{"bad", scalar(value)}}}}, scalar_map),
                        std::runtime_error);
        CHECK_THROWS_AS(
            Config({{"weights", TableValue{{"bad", ArrayValue{scalar(1.0), scalar(value)}}}}},
                   array_map),
            std::runtime_error);

        const Schema default_map{Field::Map("weights", float_type)
                                     .default_value(Value{TableValue{{"bad", scalar(value)}}})};
        CHECK_THROWS_AS(Config({}, default_map), std::runtime_error);
    }
}

TEST_CASE("Floating-point access checks narrowing without rejecting valid boundaries")
{
    const Schema schema{Field::Float("value")};
    const double limit = std::numeric_limits<float>::max();
    for (double value : {0.0, 1.25, -1.25, limit, -limit})
    {
        const Config p({{"value", scalar(value)}}, schema);
        CHECK(p.get<float>("value") == static_cast<float>(value));
    }

    for (double value : {std::nextafter(limit, std::numeric_limits<double>::infinity()),
                         std::nextafter(-limit, -std::numeric_limits<double>::infinity()), 1e100,
                         -1e100, std::numeric_limits<double>::max()})
    {
        CAPTURE(value);
        const Config p({{"value", scalar(value)}}, schema);
        CHECK_THROWS_AS(p.get<float>("value"), std::runtime_error);
        CHECK(p.get<double>("value") == value);
        CHECK(p.get<long double>("value") == static_cast<long double>(value));
    }
}

TEST_CASE("Floating-point array and map access also check narrowing")
{
    const Schema schema{Field::Float("values").array(),
                        Field::Map("weights", Type::single(FloatKind{}))};
    const Config p({{"values", ArrayValue{scalar(1.0), scalar(1e100)}},
                    {"weights", TableValue{{"large", scalar(-1e100)}}}},
                   schema);

    CHECK_THROWS_AS(p.get<std::vector<float>>("values"), std::runtime_error);
    CHECK_THROWS_AS((p.get<std::unordered_map<std::string, float>>("weights")), std::runtime_error);
    CHECK(p.get<std::vector<double>>("values").at(1) == 1e100);
    CHECK(p.get<std::unordered_map<std::string, double>>("weights").at("large") == -1e100);
}

TEST_CASE("normalization preserves inherited scalar constraints and per-entry array lengths")
{
    const auto row = Field::Int(no_name).array(2).min(2);
    const Schema schema{Field::Array("grid", row)
                            .min_elements(2)
                            .max(8)
                            .allowed_values({Scalar{2}, Scalar{4}, Scalar{6}, Scalar{8}})};
    const auto valid = make_table({{"grid", std::vector<std::vector<int>>{{2, 4}, {6, 8}}}});
    CHECK(Config(valid, schema).get<std::vector<std::vector<int>>>("grid")[1][1] == 8);
    for (const auto& rows : std::vector<std::vector<std::vector<int>>>{
             {{2, 4}}, {{2, 4}, {6}}, {{2, 4}, {0, 8}}, {{2, 4}, {6, 10}}, {{2, 4}, {3, 8}}})
    {
        CHECK_THROWS_AS(Config(make_table({{"grid", rows}}), schema), Error);
    }
    int validations = 0;
    Schema child{Field::Int("value").default_value(4)};
    child.add_validator(
        [&](const Config& config)
        {
            ++validations;
            CHECK(config.get<int>("value") == 4);
        });
    const Schema tables{
        Field::Table("children", child)
            .array()
            .default_value(Value{ArrayValue{Value{TableValue{}}, Value{TableValue{}}}})};
    tables.validate();
    CHECK(validations == 0);
    const Config config({}, tables);
    CHECK(validations == 2);
    CHECK(config.get<std::vector<Config>>("children").size() == 2);
    CHECK(validations == 2);
}

TEST_CASE("normalization processes extra keys in stable order after declared fields")
{
    std::vector<int> visited;
    Schema entry{Field::Int("id")};
    entry.add_validator([&](const Config& value) { visited.push_back(value.get<int>("id")); });
    Schema schema{Field::Int("optional").optional(), Field::Int("defaulted").default_value(7),
                  Field::Table("declared", entry)};
    schema.allow_extra_entries = true;
    schema.extra_entry_type = Type::table(entry);
    const auto raw = make_table({{"z", make_table({{"id", 3}})},
                                 {"declared", make_table({{"id", 1}})},
                                 {"a", make_table({{"id", 2}})}});
    const Config config(raw, schema);
    CHECK(visited == std::vector<int>{1, 2, 3});
    CHECK(config.get<int>("defaulted") == 7);
    CHECK_FALSE(config.contains("optional"));
    CHECK_FALSE(raw.contains("defaulted"));
    schema.allow_extra_entries = false;
    schema.extra_entry_type.reset();
    CHECK_THROWS_WITH_AS(Config(raw, schema), doctest::Contains("Unknown parameter 'a'"), Error);
}

TEST_CASE("consuming a config transfers its owned values")
{
    Config config(make_table({{"items", std::vector<int>{1, 2, 3}}}),
                  Schema{Field::Int("items").array()});
    const auto* storage = config.at("items").get<ArrayValue>().data();
    const Value value{std::move(config).values()};
    CHECK(value.get<TableValue>().at("items").get<ArrayValue>().data() == storage);
    CHECK(ValueView(value).as_table()["items"].as<std::vector<int>>() == std::vector<int>{1, 2, 3});
}

TEST_CASE("Wrapping constrained arrays preserves the depth and ownership of element constraints")
{
    auto rows =
        Field::Array("batches", Field::Int(no_name).array().min_elements(2).max_elements(3));
    const Schema original{rows};
    rows.array().min_elements(1);
    const Schema batches{rows};
    const auto valid =
        make_table({{"batches", std::vector<std::vector<std::vector<int>>>{{{1, 2}}}}});
    CHECK_NOTHROW(Config(valid, batches));
    CHECK_NOTHROW(
        Config(make_table({{"batches", std::vector<std::vector<int>>{{1, 2}}}}), original));
    CHECK_THROWS_WITH_AS(
        Config(make_table({{"batches", std::vector<std::vector<std::vector<int>>>{{{1}, {2}}}}}),
               batches),
        doctest::Contains("batches[0][0]"), Error);
    CHECK_THROWS_AS(
        Config(
            make_table({{"batches", std::vector<std::vector<std::vector<int>>>{{{1, 2, 3, 4}}}}}),
            batches),
        Error);
    CHECK_THROWS_AS(Config(make_table({{"batches", ArrayValue{}}}), batches), Error);
    rows.array();
    CHECK_NOTHROW(Config(make_table({{"batches", ArrayValue{valid.at("batches")}}}), Schema{rows}));
    CHECK_NOTHROW(Config(export_schema(Schema{rows}), exported_schema_schema()));
}
