#include <doctest/doctest.h>

#include <memory>
#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

namespace
{
struct Number
{
    int value;
    static Schema schema()
    {
        return {Field::Int("value").min(1)};
    }
    static Number from_config(const Config& config)
    {
        return {config.get<int>("value")};
    }
};

Config number_config()
{
    const Schema child{Field::Int("value").default_value(7)};
    const auto first = TableValue{};
    const auto second = make_table({{"value", 3}});
    return Config(make_table({{"single", first},
                              {"array", std::vector{first, second}},
                              {"map", make_table({{"first", first}, {"second", second}})},
                              {"empty_array", ArrayValue{}},
                              {"empty_map", TableValue{}}}),
                  Schema{Field::Table("single", child), Field::Table("array", child).array(),
                         Field::Map("map", child), Field::Table("empty_array", child).array(),
                         Field::Map("empty_map", child)});
}

// Check the public diagnostic report, including both location and original cause.
template <typename Action>
void check_error(Action action, std::string_view path, std::string_view cause)
{
    try
    {
        action();
        FAIL("Expected conversion to fail");
    }
    catch (const Error& error)
    {
        const auto report = format_error(error);
        CHECK(report.find(path) != std::string::npos);
        CHECK(report.find(cause) != std::string::npos);
    }
}
}  // namespace

TEST_CASE("Local converters construct move-only results in tables arrays and maps")
{
    const auto config = number_config();
    int calls = 0;
    const auto numbers = make_converter<std::unique_ptr<Number>>(
        [&](ValueView view)
        {
            ++calls;
            return std::make_unique<Number>(Number::from_config(view.as<Config>()));
        },
        [](const std::unique_ptr<Number>& number)
        { return make_table_value({{"value", number->value}}); });
    const auto single = config.get<std::unique_ptr<Number>>("single", numbers);
    const auto array = config.get<std::vector<std::unique_ptr<Number>>>("array", numbers);
    const auto map = config.get<std::map<std::string, std::unique_ptr<Number>>>("map", numbers);
    CHECK(calls == 5);
    CHECK(single->value == 7);
    REQUIRE(array.size() == 2);
    CHECK(array[0]->value == 7);
    CHECK(array[1]->value == 3);
    REQUIRE(map.size() == 2);
    CHECK(map.at("first")->value == 7);
    CHECK(map.at("second")->value == 3);
    CHECK(config.get<std::vector<std::unique_ptr<Number>>>("empty_array", numbers).empty());
    CHECK(config.get<std::map<std::string, std::unique_ptr<Number>>>("empty_map", numbers).empty());
    CHECK(calls == 5);
    const auto saved = to_value(array, numbers);
    CHECK(ValueView(saved).as<std::vector<Number>>()[1].value == 3);
}

TEST_CASE("Config converters preserve normalized defaults without rerunning validators")
{
    int validations = 0;
    Schema child{Field::Int("value").default_value(4)};
    child.add_validator([&](const Config&) { ++validations; });
    const Config config(make_table({{"single", TableValue{}},
                                    {"array", std::vector{TableValue{}}},
                                    {"map", make_table({{"entry", TableValue{}}})}}),
                        Schema{Field::Table("single", child), Field::Table("array", child).array(),
                               Field::Map("map", child)});
    REQUIRE(validations == 3);
    CHECK(config.get<Config>("single").get<int>("value") == 4);
    CHECK(config.get<std::vector<Config>>("array")[0].get<int>("value") == 4);
    CHECK(config.get<std::map<std::string, Config>>("map").at("entry").get<int>("value") == 4);
    CHECK(config.get<Number>("single").value == 4);
    CHECK(config.get<std::vector<Number>>("array")[0].value == 4);
    CHECK(config.get<std::map<std::string, Number>>("map").at("entry").value == 4);
    CHECK(validations == 3);
}

TEST_CASE("Converter exceptions retain field index and map-key context")
{
    const auto config = number_config();
    const auto numbers = make_converter<Number>(
        [](ValueView view) -> Number
        {
            const auto number = Number::from_config(view.as<Config>());
            if (number.value == 3)
                throw std::runtime_error("unlucky number");
            return number;
        },
        [](const Number& number) { return make_table_value({{"value", number.value}}); });
    CHECK(config.get<Number>("single", numbers).value == 7);
    check_error([&] { config.get<std::vector<Number>>("array", numbers); }, "array[1]",
                "unlucky number");
    check_error([&] { config.get<std::map<std::string, Number>>("map", numbers); }, "map.second",
                "unlucky number");
    check_error([&] { config.get<Number>("missing", numbers); }, "missing", "Missing");
}

TEST_CASE("Table conversion rejects incorrect representations before construction")
{
    Schema open;
    open.allow_extra_entries = true;
    const Config config(
        make_table(
            {{"scalar", 1}, {"array", std::vector<int>{1}}, {"map", make_table({{"bad", 1}})}}),
        open);
    int calls = 0;
    const auto numbers = make_converter<Number>(
        [&](ValueView view)
        {
            const auto child = view.as<Config>();
            ++calls;
            return Number::from_config(child);
        },
        [](const Number& number) { return make_table_value({{"value", number.value}}); });
    check_error([&] { config.get<Number>("scalar", numbers); }, "scalar", "table");
    check_error([&] { config.get<std::vector<Number>>("scalar", numbers); }, "scalar", "array");
    check_error([&] { config.get<std::map<std::string, Number>>("scalar", numbers); }, "scalar",
                "table");
    check_error([&] { config.get<std::vector<Number>>("array", numbers); }, "array[0]", "table");
    check_error([&] { config.get<std::map<std::string, Number>>("map", numbers); }, "map.bad",
                "table");
    CHECK(calls == 0);
}

TEST_CASE("Domain default conversion does not implicitly apply the domain schema")
{
    const auto child = make_table({{"value", 0}});
    const Schema permissive{Field::Int("value")};
    const Config config(
        make_table({{"single", child},
                    {"array", std::vector{child}},
                    {"map", make_table({{"entry", child}})}}),
        Schema{Field::Table("single", permissive), Field::Table("array", permissive).array(),
               Field::Map("map", permissive)});
    CHECK(config.get<Number>("single").value == 0);
    CHECK(config.get<std::vector<Number>>("array")[0].value == 0);
    CHECK(config.get<std::map<std::string, Number>>("map").at("entry").value == 0);
    const auto checked = bind<Number>().field(Field::Int("value").min(1), &Number::value);
    CHECK_THROWS_AS(config.get<Number>("single", checked), Error);
    CHECK_THROWS_AS(config.get<std::vector<Number>>("array", checked), Error);
    CHECK_THROWS_AS((config.get<std::map<std::string, Number>>("map", checked)), Error);
}

TEST_CASE("Local table converters can explicitly validate before constructing a result")
{
    const Schema empty;
    const Config config(make_table({{"single", TableValue{}},
                                    {"array", std::vector{TableValue{}}},
                                    {"map", make_table({{"entry", TableValue{}}})},
                                    {"empty_array", ArrayValue{}},
                                    {"empty_map", TableValue{}}}),
                        Schema{Field::Table("single", empty), Field::Table("array", empty).array(),
                               Field::Map("map", empty), Field::Table("empty_array", empty).array(),
                               Field::Map("empty_map", empty)});
    int validations = 0;
    Schema destination{Field::Int("value").default_value(8)};
    destination.add_validator([&](const Config&) { ++validations; });
    const auto numbers = make_converter<Number>(
        [&](ValueView view)
        {
            const auto child = view.as<Config>();
            return Number::from_config(
                Config(child.values(), destination, std::string{view.path()}));
        },
        [](const Number& number) { return make_table_value({{"value", number.value}}); });
    CHECK(config.get<Number>("single", numbers).value == 8);
    CHECK(config.get<std::vector<Number>>("array", numbers)[0].value == 8);
    CHECK(config.get<std::map<std::string, Number>>("map", numbers).at("entry").value == 8);
    CHECK(validations == 3);
    CHECK(config.get<std::vector<Number>>("empty_array", numbers).empty());
    CHECK(config.get<std::map<std::string, Number>>("empty_map", numbers).empty());
    CHECK(validations == 3);
    CHECK_FALSE(config.get<Config>("single").contains("value"));
    destination = Schema{Field::Int("required")};
    check_error([&] { config.get<Number>("single", numbers); }, "single.required", "Missing");
    check_error([&] { config.get<std::vector<Number>>("array", numbers); }, "array[0].required",
                "Missing");
    check_error([&] { config.get<std::map<std::string, Number>>("map", numbers); },
                "map.entry.required", "Missing");
}

TEST_CASE("Tensor converters supply shape and data to application conversion")
{
    const Config config(make_table({{"matrix", std::vector<std::vector<int>>{{1, 2}, {3, 4}}}}),
                        Schema{Field::Int("matrix").tensor({2, 2})});
    const auto matrix = make_converter<std::unique_ptr<Tensor<int, 2>>>(
        [](ValueView view) { return std::make_unique<Tensor<int, 2>>(view.as<Tensor<int, 2>>()); },
        [](const std::unique_ptr<Tensor<int, 2>>& value) { return to_value(*value); });
    const auto result = config.get<std::unique_ptr<Tensor<int, 2>>>("matrix", matrix);
    CHECK(result->shape() == std::array<std::size_t, 2>{2, 2});
    CHECK(result->data() == std::vector<int>{1, 2, 3, 4});
    CHECK((*result)(1, 1) == 4);
    const auto saved = to_value(result, matrix);
    CHECK(ValueView(saved).as<Tensor<int, 2>>().data() == result->data());
}

TEST_CASE("Tensor conversion rejects wrong rank ragged shape and scalar kind")
{
    Schema open;
    open.allow_extra_entries = true;
    const Config config(make_table({{"matrix", std::vector<std::vector<int>>{{1, 2}, {3, 4}}},
                                    {"jagged", std::vector<std::vector<int>>{{1}, {2, 3}}},
                                    {"strings", std::vector<std::vector<std::string>>{{"bad"}}},
                                    {"scalar", 1},
                                    {"row", std::vector<int>{1, 2}},
                                    {"empty", ArrayValue{}},
                                    {"empty_rows", std::vector<ArrayValue>{{}, {}}}}),
                        open);
    int calls = 0;
    const auto matrix = make_converter<Tensor<int, 2>>(
        [&](ValueView view)
        {
            auto tensor = view.as<Tensor<int, 2>>();
            ++calls;
            throw std::runtime_error("matrix failure");
            return tensor;
        },
        [](const Tensor<int, 2>& tensor) { return to_value(tensor); });
    CHECK_THROWS_AS((config.get<Tensor<int, 2>>("jagged", matrix)), Error);
    CHECK_THROWS_AS((config.get<Tensor<int, 2>>("strings", matrix)), Error);
    CHECK_THROWS_AS((config.get<Tensor<int, 2>>("scalar", matrix)), Error);
    CHECK_THROWS_AS((config.get<Tensor<int, 2>>("missing", matrix)), Error);
    CHECK_THROWS_AS((config.get<Tensor<int, 2>>("row", matrix)), Error);
    CHECK_THROWS_AS((config.get<Tensor<int, 1>>("matrix")), Error);
    CHECK(calls == 0);
    CHECK(config.get<Tensor<int, 2>>("empty").shape() == std::array<std::size_t, 2>{0, 0});
    CHECK(config.get<Tensor<int, 2>>("empty_rows").shape() == std::array<std::size_t, 2>{2, 0});
    check_error([&] { config.get<Tensor<int, 2>>("matrix", matrix); }, "matrix", "matrix failure");
    CHECK(calls == 1);
}
