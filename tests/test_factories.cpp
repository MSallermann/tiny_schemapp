#include <doctest/doctest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

namespace
{
struct Object
{
    virtual ~Object() = default;
    virtual int value() const = 0;
};

struct Number : Object
{
    int number;
    explicit Number(int value) : number(value) {}
    int value() const override
    {
        return number;
    }
};

struct Negated : Number
{
    using Number::Number;
    int value() const override
    {
        return -number;
    }
};

std::shared_ptr<Object> make_object(const Config& config)
{
    const auto value = config.get_single<int>("value");
    if (config.get_single<std::string>("kind") == "negated")
        return std::make_shared<Negated>(value);
    return std::make_shared<Number>(value);
}

struct StatefulFactory
{
    std::unique_ptr<int> calls = std::make_unique<int>(0);

    std::unique_ptr<Object> operator()(const Config& config)
    {
        ++*calls;
        return std::make_unique<Number>(config.get_single<int>("value"));
    }
};

struct TypedObject
{
    int value;
    static Schema schema()
    {
        return {Field::Int("value").min(1)};
    }
    static TypedObject from_config(const Config& config)
    {
        return {config.get_single<int>("value")};
    }
};

struct ParseOnly
{
    int value;
    static ParseOnly from_config(const Config& config)
    {
        return {config.get_single<int>("value")};
    }
};

std::unique_ptr<Number> tensor_total(const Tensor<int, 2>& tensor)
{
    int sum = 0;
    for (const auto value : tensor.data()) sum += value;
    return std::make_unique<Number>(sum);
}

Config object_config()
{
    const auto object =
        Schema::Tagged("kind", {{"number", Schema{Field::Int("value").default_value(7)}},
                                {"negated", Schema{Field::Int("value")}}});
    const auto first = make_table({{"kind", "number"}});
    const auto second = make_table({{"kind", "negated"}, {"value", 3}});
    return Config(make_table({{"single", first},
                              {"array", std::vector{first, second}},
                              {"map", make_table({{"first", first}, {"second", second}})},
                              {"empty_array", ArrayValue{}},
                              {"empty_map", TableValue{}}}),
                  Schema{Field::Table("single", object), Field::Table("array", object).array(),
                         Field::Map("map", object), Field::Table("empty_array", object).array(),
                         Field::Map("empty_map", object)});
}
}  // namespace

TEST_CASE("Factory getters infer polymorphic results and preserve array order and map keys")
{
    const auto config = object_config();
    auto single = config.get_single("single", make_object);
    auto array = config.get_array("array", &make_object);
    auto map = config.get_map("map", make_object);
    static_assert(std::is_same_v<decltype(single), std::shared_ptr<Object>>);
    static_assert(std::is_same_v<decltype(array), std::vector<std::shared_ptr<Object>>>);
    static_assert(
        std::is_same_v<decltype(map), std::unordered_map<std::string, std::shared_ptr<Object>>>);
    CHECK(single->value() == 7);
    REQUIRE(array.size() == 2);
    CHECK(array[0]->value() == 7);
    CHECK(array[1]->value() == -3);
    REQUIRE(map.size() == 2);
    CHECK(map.at("first")->value() == 7);
    CHECK(map.at("second")->value() == -3);
    CHECK(config.get_array("empty_array", make_object).empty());
    CHECK(config.get_map("empty_map", make_object).empty());
}

TEST_CASE("Factory getters accept move-only stateful callables and move-only results")
{
    const auto config = object_config();
    StatefulFactory factory;
    auto single = config.get_single("single", factory);
    auto array = config.get_array("array", factory);
    auto map = config.get_map("map", factory);
    static_assert(std::is_same_v<decltype(single), std::unique_ptr<Object>>);
    static_assert(std::is_same_v<decltype(array), std::vector<std::unique_ptr<Object>>>);
    static_assert(
        std::is_same_v<decltype(map), std::unordered_map<std::string, std::unique_ptr<Object>>>);
    CHECK(*factory.calls == 5);
    CHECK(single->value() == 7);
    CHECK(array[1]->value() == 3);
    CHECK(map.at("second")->value() == 3);
    CHECK(config.get_single("single", StatefulFactory{})->value() == 7);
    auto lambda = [offset = std::make_unique<int>(10)](const Config& child) mutable
    { return std::make_unique<Number>(child.get_single<int>("value") + (*offset)++); };
    auto numbers = config.get_array("array", std::move(lambda));
    CHECK(numbers[0]->value() == 17);
    CHECK(numbers[1]->value() == 14);
    const auto read = [](const Config& child) { return child.get_single<int>("value"); };
    CHECK(config.get_single("single", read) == 7);
}

TEST_CASE("Factory getters use normalized children without revalidating them")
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
    const auto copy = [](const Config& value) { return value; };
    const auto single = config.get_single("single", copy);
    const auto array = config.get_array("array", copy);
    const auto map = config.get_map("map", copy);
    CHECK(single.get_single<int>("value") == 4);
    CHECK(array[0].get_single<int>("value") == 4);
    CHECK(map.at("entry").get_single<int>("value") == 4);
    CHECK(config.get_single<ParseOnly>("single").value == 4);
    CHECK(config.get_array<ParseOnly>("array")[0].value == 4);
    CHECK(config.get_map<ParseOnly>("map").at("entry").value == 4);
    CHECK(validations == 3);
}

TEST_CASE("Factory errors preserve field index and map-key context")
{
    const auto config = object_config();
    const auto fail = [](const Config&) -> int { throw std::runtime_error("factory failure"); };
    const auto check_error = [](auto action, const std::string& path, const std::string& cause)
    {
        try
        {
            action();
            FAIL("Expected an error");
        }
        catch (const Error& error)
        {
            const auto report = format_error(error);
            CHECK(report.find(path) != std::string::npos);
            CHECK(report.find(cause) != std::string::npos);
        }
    };
    check_error([&] { config.get_single("single", fail); }, "single", "factory failure");
    int calls = 0;
    const auto second_fails = [&](const Config&) -> int
    {
        if (++calls == 2)
            throw std::runtime_error("second failed");
        return 1;
    };
    check_error([&] { config.get_array("array", second_fails); }, "array[1]", "second failed");
    CHECK(calls == 2);
    const auto map_failure = [](const Config& child) -> int
    {
        if (child.get_single<int>("value") == 3)
            throw std::runtime_error("entry failed");
        return 1;
    };
    check_error([&] { config.get_map("map", map_failure); }, "map.second", "entry failed");

    Schema open;
    open.allow_extra_entries = true;
    const Config invalid(
        make_table(
            {{"scalar", 1}, {"array", std::vector<int>{1}}, {"map", make_table({{"bad", 1}})}}),
        open);
    calls = 0;
    const auto count = [&](const Config&) { return ++calls; };
    check_error([&] { invalid.get_single("scalar", count); }, "scalar", "table");
    check_error([&] { invalid.get_array("scalar", count); }, "scalar", "array");
    check_error([&] { invalid.get_map("scalar", count); }, "scalar", "table");
    check_error([&] { invalid.get_array("array", count); }, "array[0]", "table");
    check_error([&] { invalid.get_map("map", count); }, "map.bad", "table");
    check_error([&] { invalid.get_single("missing", count); }, "missing", "Missing");
    CHECK(calls == 0);
}

TEST_CASE("Typed getters parse without implicit schema validation")
{
    const auto child = make_table({{"value", 0}});
    const Schema permissive{Field::Int("value")};
    const Config config(
        make_table({{"single", child},
                    {"array", std::vector{child}},
                    {"map", make_table({{"entry", child}})},
                    {"number", 3},
                    {"numbers", std::vector<int>{4, 5}}}),
        Schema{Field::Table("single", permissive), Field::Table("array", permissive).array(),
               Field::Map("map", permissive), Field::Int("number"), Field::Int("numbers").array()});
    CHECK(config.get_single<int>("number") == 3);
    CHECK(config.get_array<int>("numbers") == std::vector<int>{4, 5});
    CHECK(config.get_single<TypedObject>("single").value == 0);
    CHECK(config.get_array<TypedObject>("array")[0].value == 0);
    CHECK(config.get_map<TypedObject>("map").at("entry").value == 0);
    CHECK(config.get_single<ParseOnly>("single").value == 0);
    CHECK(config.get_array<ParseOnly>("array")[0].value == 0);
    CHECK(config.get_map<ParseOnly>("map").at("entry").value == 0);
    CHECK_THROWS_AS(config.get_single<TypedObject>("single", TypedObject::schema()), Error);
    CHECK_THROWS_AS(config.get_array<TypedObject>("array", TypedObject::schema()), Error);
    CHECK_THROWS_AS(config.get_map<TypedObject>("map", TypedObject::schema()), Error);
    CHECK(config.get_single<TypedObject>("single", permissive).value == 0);
    CHECK(config.get_array<TypedObject>("array", permissive)[0].value == 0);
    CHECK(config.get_map<TypedObject>("map", permissive).at("entry").value == 0);
    CHECK(config.get_array("array", TypedObject::from_config)[0].value == 0);
    CHECK(config.get_map("map", TypedObject::from_config).at("entry").value == 0);
}

TEST_CASE("Explicit getter schemas normalize each child before invoking typed or factory parsers")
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
    StatefulFactory factory;
    auto single = config.get_single("single", destination, factory);
    auto array = config.get_array("array", destination, factory);
    auto map = config.get_map("map", destination, factory);
    static_assert(std::is_same_v<decltype(single), std::unique_ptr<Object>>);
    static_assert(std::is_same_v<decltype(array), std::vector<std::unique_ptr<Object>>>);
    static_assert(
        std::is_same_v<decltype(map), std::unordered_map<std::string, std::unique_ptr<Object>>>);
    CHECK(single->value() == 8);
    CHECK(array[0]->value() == 8);
    CHECK(map.at("entry")->value() == 8);
    CHECK(*factory.calls == 3);
    CHECK(validations == 3);
    CHECK(config.get_single<ParseOnly>("single", destination).value == 8);
    CHECK(config.get_array<ParseOnly>("array", destination)[0].value == 8);
    CHECK(config.get_map<ParseOnly>("map", destination).at("entry").value == 8);
    CHECK(validations == 6);
    CHECK(config.get_array("empty_array", destination, factory).empty());
    CHECK(config.get_map("empty_map", destination, factory).empty());
    CHECK(*factory.calls == 3);
    CHECK_FALSE(config.get_table("single").contains("value"));
    CHECK(config.get_single("single", destination, StatefulFactory{})->value() == 8);
}

TEST_CASE("Explicit schema failures carry child paths and do not invoke factories")
{
    const auto config = object_config();
    const auto strict = Schema::Tagged("kind", {{"number", Schema{Field::Int("value").min(10)}},
                                                {"negated", Schema{Field::Int("value").min(10)}}});
    int calls = 0;
    const auto factory = [&](const Config& child)
    {
        ++calls;
        return make_object(child);
    };
    const auto check_error = [](auto action, const std::string& path)
    {
        try
        {
            action();
            FAIL("Expected schema validation to fail");
        }
        catch (const Error& error)
        {
            const auto report = format_error(error);
            CHECK(report.find(path) != std::string::npos);
            CHECK(report.find("minimum") != std::string::npos);
        }
    };
    check_error([&] { config.get_single("single", strict, factory); }, "single.value");
    check_error([&] { config.get_array("array", strict, factory); }, "array[0].value");
    // Use a single entry so the map failure path is deterministic.
    const Config named(
        make_table({{"map", make_table({{"entry", config.get_table("single")}})}}),
        Schema{Field::Map("map", Schema{Field::String("kind"), Field::Int("value")})});
    check_error([&] { named.get_map("map", strict, factory); }, "map.entry.value");
    CHECK(calls == 0);
    const auto relaxed = Schema::Tagged("kind", {{"number", Schema{Field::Int("value").min(0)}},
                                                 {"negated", Schema{Field::Int("value").min(0)}}});
    CHECK(config.get_single("single", relaxed, &make_object)->value() == 7);
    CHECK(config.get_array("array", relaxed, make_object)[1]->value() == -3);
    CHECK(config.get_map("map", relaxed, make_object).at("second")->value() == -3);
}

TEST_CASE("Table factory getters alias single-object construction and explicit validation")
{
    const auto config = object_config();
    auto shared = config.get_table("single", &make_object);
    static_assert(std::is_same_v<decltype(shared), std::shared_ptr<Object>>);
    CHECK(shared->value() == 7);
    StatefulFactory factory;
    auto unique = config.get_table("single", factory);
    static_assert(std::is_same_v<decltype(unique), std::unique_ptr<Object>>);
    CHECK(unique->value() == 7);
    CHECK(*factory.calls == 1);
    const auto destination = Schema::Tagged(
        "kind",
        {{"number", Schema{Field::Int("value").min(0), Field::Int("extra").default_value(12)}}});
    const auto extra =
        config.get_table("single", destination, [](const Config& child)
                         { return std::make_unique<int>(child.get_single<int>("extra")); });
    CHECK(*extra == 12);
    CHECK_FALSE(config.get_table("single").contains("extra"));
    CHECK_THROWS_AS(config.get_table("single", Schema{Field::Int("missing")}, factory), Error);
    CHECK(*factory.calls == 1);
    CHECK_THROWS_AS(config.get_table("array", factory), Error);
    CHECK_THROWS_AS(config.get_table("missing", factory), Error);
    try
    {
        config.get_table("single",
                         [](const Config&) -> int { throw std::runtime_error("table failure"); });
        FAIL("Expected factory failure");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error).find("single") != std::string::npos);
        CHECK(format_error(error).find("table failure") != std::string::npos);
    }
}

TEST_CASE("Tensor factories receive parsed shape and values and infer move-only results")
{
    const Config config(make_table({{"matrix", std::vector<std::vector<int>>{{1, 2}, {3, 4}}}}),
                        Schema{Field::Int("matrix").tensor({2, 2})});
    auto total = config.get_tensor<int, 2>("matrix", &tensor_total);
    static_assert(std::is_same_v<decltype(total), std::unique_ptr<Number>>);
    CHECK(total->value() == 10);
    auto stateful = [calls = std::make_unique<int>(0)](const Tensor<int, 2>& tensor) mutable
    {
        ++*calls;
        CHECK(tensor.shape() == std::array<std::size_t, 2>{2, 2});
        CHECK(tensor.data() == std::vector<int>{1, 2, 3, 4});
        return std::make_unique<Number>(tensor(1, 0) + *calls);
    };
    CHECK(config.get_tensor<int, 2>("matrix", stateful)->value() == 4);
    CHECK(config.get_tensor<int, 2>("matrix", std::move(stateful))->value() == 5);
    CHECK(config.get_tensor<int, 2>("matrix")(1, 1) == 4);
}

TEST_CASE("Tensor parsing fails before the factory runs and factory failures retain context")
{
    Schema open;
    open.allow_extra_entries = true;
    const Config config(make_table({{"matrix", std::vector<std::vector<int>>{{1, 2}, {3, 4}}},
                                    {"jagged", std::vector<std::vector<int>>{{1}, {2, 3}}},
                                    {"strings", std::vector<std::vector<std::string>>{{"bad"}}},
                                    {"scalar", 1}}),
                        open);
    int calls = 0;
    const auto factory = [&](const Tensor<int, 2>&) { return ++calls; };
    CHECK_THROWS_AS((config.get_tensor<int, 2>("jagged", factory)), Error);
    CHECK_THROWS_AS((config.get_tensor<int, 2>("strings", factory)), Error);
    CHECK_THROWS_AS((config.get_tensor<int, 2>("scalar", factory)), Error);
    CHECK_THROWS_AS((config.get_tensor<int, 2>("missing", factory)), Error);
    CHECK(calls == 0);
    try
    {
        config.get_tensor<int, 2>("matrix", [](const Tensor<int, 2>&) -> int
                                  { throw std::runtime_error("tensor failure"); });
        FAIL("Expected factory failure");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error).find("matrix") != std::string::npos);
        CHECK(format_error(error).find("tensor failure") != std::string::npos);
    }
}
