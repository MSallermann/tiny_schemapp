#include "value_test_helpers.hpp"

#include <doctest/doctest.h>
#include <limits>

using namespace tiny_schema;

namespace
{
using Matrix = std::vector<std::vector<double>>;
using Cube = std::vector<Matrix>;

// Capture the public diagnostic, including user exceptions where present.
template <typename Operation>
std::string report(Operation operation)
{
    try
    {
        operation();
    }
    catch (const Error& error)
    {
        return format_error(error);
    }
    FAIL("Expected a tiny_schema::Error");
    return {};
}
}  // namespace

TEST_CASE("Empty nested exception slots remain ordinary diagnostic messages")
{
    try
    {
        std::throw_with_nested(Error("rejected"));
    }
    catch (const std::exception& error)
    {
        CHECK(format_error(error) == "rejected");
    }

    Schema schema;
    schema.add_validator([](const Config&) { std::throw_with_nested(Error("rejected")); });
    CHECK(report([&] { const Config config({}, schema); }) ==
          "Error while validating table '<root>'\n  caused by: rejected");
}

TEST_CASE("Tensor errors identify the row and prioritize declared extents")
{
    const Schema schema{
        Field::Table("simulation", {Field::Float("positions").tensor({Extent::Dynamic, 3})})};
    const auto raw =
        make_table({{"simulation", make_table_value({{"positions", Matrix{{1, 2, 3}, {4, 5}}}})}});
    CHECK(report([&] { Config config(raw, schema); }) ==
          "simulation.positions[1]: expected 3 elements, got 2.\n"
          "  Expected shape: [*, 3] (* means any length).");

    const Schema one_row{Field::Float("positions").tensor({1, 3})};
    CHECK(
        report(
            [&]
            { Config config(make_table({{"positions", Matrix{{1, 2, 3}, {4, 5}}}}), one_row); }) ==
        "Configuration validation failed (2 errors):\n"
        "  positions: expected 1 element, got 2.\n    Expected shape: [1, 3].\n"
        "  positions[1]: expected 3 elements, got 2.\n    Expected shape: [1, 3].");
}

TEST_CASE("Tensor shape mismatches are consistent across schema and converter checks")
{
    const Cube cube{{{1, 2}, {3, 4}}, {{5, 6, 7}, {8, 9, 10}}};
    const auto value = to_value(cube);
    const Schema schema{
        Field::Float("grid").tensor({Extent::Dynamic, Extent::Dynamic, Extent::Dynamic})};
    const auto validation = report([&] { Config config(make_table({{"grid", value}}), schema); });
    CHECK(validation ==
          "Configuration validation failed (2 errors):\n"
          "  grid[1][0]: expected 2 elements to match grid[0][0], got 3.\n"
          "    Arrays along this dimension must have the same length.\n"
          "    Expected shape: [*, *, *] (* means any length).\n"
          "  grid[1][1]: expected 2 elements to match grid[0][0], got 3.\n"
          "    Arrays along this dimension must have the same length.\n"
          "    Expected shape: [*, *, *] (* means any length).");
    // Direct conversion stops at the first error; schema validation collects every row.
    CHECK(report([&] { read_value<Tensor<double, 3>>(value, "grid"); }) ==
          "grid[1][0]: expected 2 elements to match grid[0][0], got 3.\n"
          "  Arrays along this dimension must have the same length.\n"
          "  Expected shape: [*, *, *] (* means any length).");

    const auto rank_four = to_value(std::vector<Cube>{Cube{{{1, 2}}}, Cube{{{3, 4, 5}}}});
    const Schema four{Field::Float("grid").tensor({2, 1, 1, Extent::Dynamic})};
    CHECK(report([&] { Config config(make_table({{"grid", rank_four}}), four); })
              .find("grid[1][0][0]: expected 2 elements to match grid[0][0][0], got 3.") == 0);

    const Schema defaults{
        Field::Float("grid").tensor({2, 2, Extent::Dynamic}).default_value(value)};
    CHECK(report([&] { defaults.validate(); }).find("grid (default)[1][0]") == 0);
}

TEST_CASE("Rectangular dimensions do not constrain independently declared ragged arrays")
{
    const Cube data{{{1, 2}, {3, 4}}, {{5, 6, 7}, {8, 9, 10}, {11, 12, 13}}};
    const auto raw = make_table({{"grid", data}});
    const Schema ragged{Field::Float("grid").array().array().array()};
    CHECK(Config(raw, ragged).get<Cube>("grid") == data);

    // Each matrix is rectangular, but the outer batch does not require matching shapes.
    const Schema batch{Field::Float("grid").tensor({Extent::Dynamic, Extent::Dynamic}).array()};
    CHECK(Config(raw, batch).get<std::vector<Tensor<double, 2>>>("grid")[1].shape() ==
          std::array<std::size_t, 2>{3, 3});

    const Schema tensor{
        Field::Float("grid").tensor({Extent::Dynamic, Extent::Dynamic, Extent::Dynamic})};
    CHECK_THROWS_AS(Config(raw, tensor), Error);

    // A non-rectangular middle level permits different row widths within each plane.
    const Schema partial{Field::Float("grid").array().array().array(2, true)};
    const Cube uneven{{{1}, {2, 3}}, {{4, 5, 6}, {7}}};
    CHECK(Config(make_table({{"grid", uneven}}), partial).get<Cube>("grid") == uneven);
}

TEST_CASE("Empty tensor dimensions retain their observed lengths")
{
    const Schema schema{Field::Float("grid").tensor({2, 2, Extent::Dynamic})};
    const Cube empty{{{}, {}}, {{}, {}}};
    const Config config(make_table({{"grid", empty}}), schema);
    CHECK(config.get<Tensor<double, 3>>("grid").shape() == std::array<std::size_t, 3>{2, 2, 0});

    const Cube mixed{{{}, {}}, {{1}, {2}}};
    CHECK(report([&] { Config invalid(make_table({{"grid", mixed}}), schema); })
              .find("grid[1][0]: expected 0 elements to match grid[0][0], got 1.") !=
          std::string::npos);

    const Schema dynamic{Field::Float("grid").tensor({Extent::Dynamic, 3})};
    const Config no_rows(make_table({{"grid", ArrayValue{}}}), dynamic);
    CHECK(no_rows.get<Tensor<double, 2>>("grid").shape() == std::array<std::size_t, 2>{0, 0});
}

TEST_CASE("Wrong tensor rank and scalar kinds describe the expected value")
{
    const Schema matrix{Field::Float("matrix").tensor({2, 3})};
    CHECK(report([&]
                 { Config config(make_table({{"matrix", std::vector<double>{1, 2}}}), matrix); }) ==
          "Configuration validation failed (2 errors):\n"
          "  matrix[0]: expected an array of 3 floating-point numbers, got 1 (floating-point "
          "number).\n"
          "    Expected shape: [2, 3].\n"
          "  matrix[1]: expected an array of 3 floating-point numbers, got 2 (floating-point "
          "number).\n"
          "    Expected shape: [2, 3].");

    const Schema vector{Field::Float("weights").tensor({3})};
    CHECK(
        report([&] { Config config(make_table({{"weights", Matrix{{1}, {2}, {3}}}}), vector); }) ==
        "Configuration validation failed (3 errors):\n"
        "  weights[0]: expected a floating-point number, got an array of 1 element.\n"
        "    Expected shape: [3].\n"
        "  weights[1]: expected a floating-point number, got an array of 1 element.\n"
        "    Expected shape: [3].\n"
        "  weights[2]: expected a floating-point number, got an array of 1 element.\n"
        "    Expected shape: [3].");

    const auto bad = Value{ArrayValue{to_value(std::vector<double>{1, 2}),
                                      Value{ArrayValue{to_value(3.0), to_value("bad")}}}};
    const Schema schema{Field::Float("matrix").tensor({Extent::Dynamic, Extent::Dynamic})};
    const auto message = report([&] { Config config(make_table({{"matrix", bad}}), schema); });
    CHECK(message ==
          "matrix[1][1]: expected a floating-point number, got \"bad\" (string).\n"
          "  Expected shape: [*, *] (* means any length).");
    CHECK(report([&] { read_value<Tensor<double, 2>>(bad, "matrix"); }) == message);
    CHECK(report([&] { read_value<Matrix>(bad, "matrix"); }) ==
          "matrix[1][1]: expected a floating-point number, got \"bad\" (string).");

    const auto scalar = to_value(1);
    CHECK(report([&] { ValueView(scalar).as<double>(); }) ==
          "<root>: expected a floating-point number, got 1 (integer).");
}

TEST_CASE("Bounds and lengths include the received value without rounding tiny bounds to zero")
{
    const Schema schema{Field::Float("weights").tensor({2, 2}).min(0.0)};
    CHECK(
        report([&]
               { Config config(make_table({{"weights", Matrix{{1, 2}, {3, -0.5}}}}), schema); }) ==
        "weights[1][1]: expected a value >= 0, got -0.5.\n  Expected shape: [2, 2].");
    CHECK(report(
              [&]
              {
                  Config config(make_table({{"step", 0.0}}),
                                {Field::Float("step").greater_than(1e-8)});
              }) == "step: expected a value > 1e-08, got 0.");
    CHECK(
        report([&]
               { Config config(make_table({{"step", 2}}), {Field::Int("step").less_than(2)}); }) ==
        "step: expected a value < 2, got 2.");
    CHECK(report([&] { Config config(make_table({{"step", 3}}), {Field::Int("step").max(2)}); }) ==
          "step: expected a value <= 2, got 3.");

    const auto values = to_value(std::vector<int>{1, 2});
    CHECK(report(
              [&]
              {
                  Config config(make_table({{"items", values}}),
                                {Field::Int("items").array().min_elements(3)});
              })
              .find("items: expected at least 3 elements, got 2.") == 0);
    CHECK(report(
              [&]
              {
                  Config config(make_table({{"items", values}}),
                                {Field::Int("items").array().max_elements(1)});
              })
              .find("items: expected at most 1 element, got 2.") == 0);
    CHECK(report([&] { read_value<std::array<int, 3>>(values, "items"); }) ==
          "items: expected 3 elements, got 2.");

    const auto infinity = std::numeric_limits<double>::infinity();
    CHECK(report([&] { Config config(make_table({{"value", infinity}}), {Field::Float("value")}); })
              .find("value: expected a finite floating-point number, got ") == 0);
}

TEST_CASE("Diagnostic previews escape strings and keep literal keys unambiguous")
{
    const auto raw = make_table(
        {{"groups",
          make_table_value({{"a.b", make_table_value({{"values", std::vector<std::string>{
                                                                     "ok", "bad\n\"value"}}})}})}});
    const Schema schema{Field::Map("groups", Schema{Field::Float("values").tensor({2})})};
    const auto message = report([&] { Config config(raw, schema); });
    CHECK(message.find("groups[\"a.b\"].values[0]") != std::string::npos);
    CHECK(message.find("\"ok\" (string)") != std::string::npos);

    const auto text = to_value("bad\n\"value");
    CHECK(report([&] { ValueView(text, "value").as<int>(); }) ==
          "value: expected an integer, got \"bad\\n\\\"value\" (string).");
    const auto long_text = to_value(std::string(10000, 'x'));
    const auto abbreviated = report([&] { ValueView(long_text, "value").as<double>(); });
    CHECK(abbreviated.size() < 200);
    CHECK(abbreviated.find("... (10000 bytes)") != std::string::npos);

    const Config literal(make_table({{"a.b[0]", "text"}}), {Field::String("a.b[0]")});
    CHECK(report([&] { literal.get<int>("a.b[0]"); }).find("[\"a.b[0]\"]:") == 0);
    CHECK(report([&] { literal["a.b[0]"].as<int>(); }).find("[\"a.b[0]\"]:") == 0);
}

TEST_CASE("Nested user converter exceptions retain their cause with one value context")
{
    struct Item
    {
    };
    const auto conversion = make_converter<Item>(
        [](ValueView) -> Item { throw std::runtime_error("application rejection"); },
        [](const Item&) { return to_value(0); });
    const auto raw = to_value(std::vector<std::vector<int>>{{1}});
    try
    {
        ValueView(raw, "items").as<std::vector<std::vector<Item>>>(conversion);
        FAIL("Expected the application converter to reject the value");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error) ==
              "items[0][0]: conversion failed.\n"
              "  caused by: application rejection");
        CHECK_THROWS_WITH_AS(std::rethrow_if_nested(error), "application rejection",
                             std::runtime_error);
    }
}

TEST_CASE("Domain factories retain their input location when using relative Config access")
{
    struct Item
    {
        int count;
        static Item from_config(const Config& config)
        {
            return {config.get<int>("count")};
        }
    };
    const auto value = to_value(std::vector{make_table({{"count", "bad"}})});
    CHECK(report([&] { read_value<std::vector<Item>>(value, "items"); }) ==
          "items[0]: construction failed.\n"
          "  caused by: count: expected an integer, got \"bad\" (string).");
}

TEST_CASE("Binding construction failures retain the containing record location")
{
    struct Base
    {
        virtual ~Base() = default;
        virtual std::string kind() const = 0;
    };
    struct Item : Base
    {
        unsigned char count{};
        std::vector<Item> children;
        std::string kind() const override
        {
            return "item";
        }
    };
    const auto item =
        bind<Item>()
            .field(Field::Int("count"), &Item::count)
            .field(Field::Array("children", Schema::self).default_empty(), &Item::children);
    const auto raw = to_value(std::vector{make_table({{"count", 256}})});
    const std::string expected =
        "items[0]: construction failed.\n"
        "  caused by: items[0].count: 256 is outside the range of the requested integer type.";
    CHECK(report([&] { ValueView(raw, "items").as<std::vector<Item>>(item); }) == expected);

    const auto tagged_item = tagged<std::unique_ptr<Base>>("kind").add_case("item", item);
    const auto tagged_raw = to_value(std::vector{make_table({{"kind", "item"}, {"count", 256}})});
    CHECK(
        report(
            [&]
            {
                ValueView(tagged_raw, "items").as<std::vector<std::unique_ptr<Base>>>(tagged_item);
            }) == expected);

    auto recursive_raw = to_value(std::vector{make_table({{"count", 1}, {"children", raw}})});
    const std::string recursive_expected =
        "items[0]: construction failed.\n"
        "  caused by: items[0].children[0]: construction failed.\n"
        "    caused by: items[0].children[0].count: 256 is outside the range of the requested "
        "integer type.";
    CHECK(report([&] { ValueView(recursive_raw, "items").as<std::vector<Item>>(item); }) ==
          recursive_expected);
    recursive_raw.get<ArrayValue>()[0].get<TableValue>().emplace("kind", to_value("item"));
    CHECK(report(
              [&]
              {
                  ValueView(recursive_raw, "items")
                      .as<std::vector<std::unique_ptr<Base>>>(tagged_item);
              }) == recursive_expected);

    const auto rejected = bind<Item>().construct(
        [](const Config&) -> Item { throw std::runtime_error("application rejection"); });
    const auto empty = to_value(std::vector{make_table({})});
    CHECK(report([&] { ValueView(empty, "items").as<std::vector<Item>>(rejected); }) ==
          "items[0]: construction failed.\n  caused by: application rejection");
}

TEST_CASE("Validation collects sibling and tensor element failures in one report")
{
    const Schema schema{Field::Table(
        "simulation",
        {Field::Int("steps").min(1), Field::Float("positions").tensor({Extent::Dynamic, 3})})};
    const Value positions{
        ArrayValue{to_value(std::vector<double>{1, 2}),
                   Value{ArrayValue{to_value("bad"), to_value(3.0), to_value(4.0)}},
                   to_value(std::vector<double>{5, 6, 7})}};
    const auto raw =
        make_table({{"simulation", make_table_value({{"steps", 0}, {"positions", positions}})}});
    const std::string expected =
        "Configuration validation failed (3 errors):\n"
        "  simulation.steps: expected a value >= 1, got 0.\n"
        "  simulation.positions[0]: expected 3 elements, got 2.\n"
        "    Expected shape: [*, 3] (* means any length).\n"
        "  simulation.positions[1][0]: expected a floating-point number, got \"bad\" (string).\n"
        "    Expected shape: [*, 3] (* means any length).";
    try
    {
        Config config(raw, schema);
        FAIL("Expected all three input failures");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()} == expected);
        CHECK(format_error(error) == expected);
    }
    CHECK(ValueView(raw.at("simulation")).as_table()["positions"].as_array()[0].as_array().size() ==
          2);
}

TEST_CASE("Validation skips invalid branches and orders map and unknown keys deterministically")
{
    const Schema child{Field::Int("count").min(1), Field::Int("other")};
    const Schema schema{Field::Table("missing", child), Field::Table("wrong", child),
                        Field::Table("defaulted", child).default_value(make_table_value({})),
                        Field::Map("weights", Field::Float(no_name).min(0.0))};
    const auto raw = make_table({{"wrong", 2},
                                 {"weights", make_table_value({{"z", -2.0}, {"a", "bad"}})},
                                 {"z_extra", true},
                                 {"a_extra", true}});
    const auto message = report([&] { Config config(raw, schema); });
    CHECK(message.find("Configuration validation failed (8 errors):") == 0);
    CHECK(message.find("missing: missing required value; expected a table.") != std::string::npos);
    CHECK(message.find("missing.count") == std::string::npos);
    CHECK(message.find("wrong: expected a table, got 2 (integer).") != std::string::npos);
    CHECK(message.find("wrong.count") == std::string::npos);
    CHECK(message.find("defaulted.count") < message.find("defaulted.other"));
    CHECK(message.find("weights.a: expected a floating-point number") <
          message.find("weights.z: expected a value >= 0"));
    CHECK(message.find("numeric bounds require") == std::string::npos);
    CHECK(message.find("'a_extra'") < message.find("'z_extra'"));
    CHECK(message.find("Unknown parameter 'wrong'") == std::string::npos);
}

TEST_CASE(
    "All validators run on valid tables while invalid tables and their parents skip callbacks")
{
    std::vector<std::string> calls;
    Schema entry{Field::Int("id"), Field::Int("limit").default_value(5)};
    entry.add_validator(
        [&](const Config& config)
        {
            calls.push_back("first");
            CHECK(config.get<int>("limit") == 5);
            CHECK(config.get<int>("id") == 7);
            try
            {
                throw std::runtime_error("application cause");
            }
            catch (...)
            {
                std::throw_with_nested(Error("first rejection"));
            }
        });
    entry.add_validator(
        [&](const Config&)
        {
            calls.push_back("second");
            throw 42;
        });
    entry.add_validator([&](const Config&) { calls.push_back("third"); });
    Schema schema{Field::Table("items", entry).array()};
    schema.add_validator([&](const Config&)
                         { FAIL("An invalid child reached its parent validator"); });
    const auto raw = make_table({{"items", std::vector{make_table({}), make_table({{"id", 7}})}}});
    const auto message = report([&] { Config config(raw, schema); });
    CHECK(calls == std::vector<std::string>{"first", "second", "third"});
    CHECK(message ==
          "Configuration validation failed (3 errors):\n"
          "  items[0].id: missing required value; expected an integer.\n"
          "  Error while validating table 'items[1]'\n"
          "    caused by: first rejection\n"
          "      caused by: application cause\n"
          "  Error while validating table 'items[1]'\n"
          "    caused by: <non-standard exception>");
}

TEST_CASE("Invalid tagged entries do not stop sibling validation or invent payload failures")
{
    Schema payload{Field::Int("a").min(1), Field::Int("b").min(1)};
    payload.add_validator([](const Config&) { FAIL("An invalid payload reached its validator"); });
    const auto tagged_schema = Schema::Tagged("kind", {{"known", payload}});
    const Schema schema{Field::Table("items", tagged_schema).array()};
    const auto raw =
        make_table({{"items", std::vector{make_table({{"kind", "unknown"}}), make_table({}),
                                          make_table({{"kind", 5}}),
                                          make_table({{"kind", "known"}, {"a", 0}, {"b", 0}})}}});
    const auto message = report([&] { Config config(raw, schema); });
    CHECK(message.find("Configuration validation failed (5 errors):") == 0);
    CHECK(message.find("Unknown tag 'unknown'") != std::string::npos);
    CHECK(message.find("items[1]'") != std::string::npos);
    CHECK(message.find("items[2]'") != std::string::npos);
    CHECK(message.find("items[3].a: expected a value >= 1") != std::string::npos);
    CHECK(message.find("items[3].b: expected a value >= 1") != std::string::npos);
    CHECK(message.find("items[0].a") == std::string::npos);
    CHECK(message.find("items[1].a") == std::string::npos);
    CHECK(message.find("items[2].a") == std::string::npos);
}

TEST_CASE(
    "Bindings aggregate validation before construction and declarations still fail immediately")
{
    struct Pair
    {
        int a;
        int b;
    };
    int constructions = 0;
    int validator_calls = 0;
    const auto binding = bind<Pair>()
                             .field(Field::Int("a").min(1), &Pair::a)
                             .field(Field::Int("b").min(1), &Pair::b)
                             .add_validator([&](const Config&) { ++validator_calls; })
                             .construct(
                                 [&](const Config& config)
                                 {
                                     ++constructions;
                                     return Pair{config.get<int>("a"), config.get<int>("b")};
                                 });
    const auto raw = make_table_value({{"a", 0}, {"b", 0}});
    CHECK(report([&] { binding.read(ValueView(raw, "pair")); }) ==
          "Configuration validation failed (2 errors):\n"
          "  pair.a: expected a value >= 1, got 0.\n"
          "  pair.b: expected a value >= 1, got 0.");
    CHECK(constructions == 0);
    CHECK(validator_calls == 0);
    const auto valid = make_table_value({{"a", 1}, {"b", 2}});
    CHECK(binding.read(ValueView(valid)).b == 2);
    CHECK(constructions == 1);
    CHECK(validator_calls == 1);

    Schema invalid{Field::String("bad").min(0), Field::Int("missing")};
    invalid.add_validator([](const Config&) { FAIL("Invalid schema reached normalization"); });
    const auto error = report([&] { Config config(make_table({}), invalid); });
    CHECK(error.find("but is not numeric") != std::string::npos);
    CHECK(error.find("missing required") == std::string::npos);
    CHECK(error.find("Configuration validation failed") == std::string::npos);
}
