#include <doctest/doctest.h>
#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

TEST_CASE("Checked insertion rejects self and ancestor moves without changing either value")
{
    // Both new-key insertion and vector growth must reject cycles before consuming the owner.
    Value array{ArrayValue{}};
    CHECK_THROWS_WITH_AS(array.append(std::move(array)), doctest::Contains("owning cycle"), Error);
    CHECK(array.get<ArrayValue>().empty());
    Value table{TableValue{}};
    CHECK_THROWS_WITH_AS(table.insert_or_assign("self", std::move(table)),
                         doctest::Contains("owning cycle"), Error);
    CHECK(table.get<TableValue>().empty());

    Value parent = make_table_value({{"items", ArrayValue{make_table_value({{"value", 42}})}}});
    auto& items = parent.get<TableValue>().at("items");
    auto& child = items.get<ArrayValue>().front();
    CHECK_THROWS_WITH_AS(items.append(std::move(parent)), doctest::Contains("own descendant"),
                         Error);
    CHECK_THROWS_WITH_AS(child.insert_or_assign("value", std::move(parent)),
                         doctest::Contains("own descendant"), Error);
    CHECK_THROWS_WITH_AS(child.insert_or_assign("ancestor", std::move(items)),
                         doctest::Contains("own descendant"), Error);
    REQUIRE(parent.get<TableValue>().size() == 1);
    REQUIRE(items.get<ArrayValue>().size() == 1);
    REQUIRE(child.get<TableValue>().size() == 1);
    CHECK(ValueView(child.get<TableValue>().at("value")).as<int>() == 42);
}

TEST_CASE("Checked insertion takes independent snapshots of aliased copy sources")
{
    // Copying an owner into its own subtree is valid if the snapshot precedes the insertion.
    Value array{ArrayValue{to_value(1)}};
    array.append(array);
    REQUIRE(array.get<ArrayValue>().size() == 2);
    auto& snapshot = array.get<ArrayValue>().back();
    CHECK(ValueView(snapshot).as<std::vector<int>>() == std::vector<int>{1});
    snapshot.get<ArrayValue>().front() = to_value(2);
    CHECK(ValueView(array.get<ArrayValue>().front()).as<int>() == 1);

    Value table = make_table_value({{"child", TableValue{}}});
    table.get<TableValue>().at("child").insert_or_assign("snapshot", table);
    const auto& nested_copy = table.get<TableValue>().at("child").get<TableValue>().at("snapshot");
    REQUIRE(nested_copy.get<TableValue>().size() == 1);
    CHECK(nested_copy.get<TableValue>().at("child").get<TableValue>().empty());
    table.insert_or_assign("copy", table);
    REQUIRE(table.get<TableValue>().size() == 2);
    CHECK_FALSE(table.get<TableValue>().at("copy").get<TableValue>().contains("copy"));
}

TEST_CASE("Checked insertion moves independent values and safely handles descendant aliases")
{
    // A borrowed source can be invalidated by vector growth or by replacement of its ancestor.
    Value array{ArrayValue{}};
    Value source = to_value(7);
    array.append(std::move(source));
    CHECK(source.holds<Null>());
    auto& entries = array.get<ArrayValue>();
    while (entries.size() < entries.capacity()) entries.push_back(to_value(0));
    const auto old_size = entries.size();
    array.append(std::move(entries.front()));  // Force reallocation while moving a direct child.
    REQUIRE(entries.size() == old_size + 1);
    CHECK(entries.front().holds<Null>());
    CHECK(ValueView(entries.back()).as<int>() == 7);

    Value table = make_table_value({{"entry", make_table_value({{"child", "payload"}})}});
    table.insert_or_assign(
        "entry", std::move(table.get<TableValue>().at("entry").get<TableValue>().at("child")));
    CHECK(ValueView(table.get<TableValue>().at("entry")).as<std::string>() == "payload");
    table.insert_or_assign("entry", std::move(table.get<TableValue>().at("entry")));
    CHECK(ValueView(table.get<TableValue>().at("entry")).as<std::string>() == "payload");
    Value replacement = to_value(9);
    table.insert_or_assign("entry", std::move(replacement));
    CHECK(replacement.holds<Null>());
    CHECK(ValueView(table.get<TableValue>().at("entry")).as<int>() == 9);
    table.insert_or_assign("literal.key", to_value(11));
    CHECK(ValueView(table.get<TableValue>().at("literal.key")).as<int>() == 11);
}

TEST_CASE("Checked insertion diagnoses category errors before consuming its source")
{
    // Checked helpers must report library errors instead of exposing std::bad_variant_access.
    Value source = to_value("unchanged");
    for (Value destination : {Value{Null{}}, to_value(1), Value{TableValue{}}})
    {
        CHECK_THROWS_WITH_AS(destination.append(source), doctest::Contains("array destination"),
                             Error);
        CHECK_THROWS_WITH_AS(destination.append(std::move(source)),
                             doctest::Contains("array destination"), Error);
        CHECK(ValueView(source).as<std::string>() == "unchanged");
    }
    for (Value destination : {Value{Null{}}, to_value(1), Value{ArrayValue{}}})
    {
        CHECK_THROWS_WITH_AS(destination.insert_or_assign("key", source),
                             doctest::Contains("table destination"), Error);
        CHECK_THROWS_WITH_AS(destination.insert_or_assign("key", std::move(source)),
                             doctest::Contains("table destination"), Error);
        CHECK(ValueView(source).as<std::string>() == "unchanged");
    }
}

TEST_CASE("Value visitors expose borrowed const categories through values views and validators")
{
    // Compile every visitor branch: no branch may expose mutable storage or an owning pointer.
    const auto category = [](auto& value) -> std::string_view
    {
        using T = std::remove_cvref_t<decltype(value)>;
        static_assert(std::is_const_v<std::remove_reference_t<decltype(value)>>);
        static_assert(std::is_same_v<T, Scalar> || std::is_same_v<T, Null> ||
                      std::is_same_v<T, ArrayValue> || std::is_same_v<T, TableValue>);
        if constexpr (std::is_same_v<T, ArrayValue>)
            return "array";
        else if constexpr (std::is_same_v<T, TableValue>)
            return "table";
        else if constexpr (std::is_same_v<T, Scalar>)
            return "scalar";
        else
            return "null";
    };
    const std::array<Value, 4> values{Value{ArrayValue{}}, Value{TableValue{}}, to_value(1),
                                      Value{Null{}}};
    const std::array<std::string_view, 4> names{"array", "table", "scalar", "null"};
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        CHECK(values[i].visit(category) == names[i]);
        CHECK(ValueView(values[i]).value().visit(category) == names[i]);
        const int result = 42;
        CHECK(&values[i].visit([&](const auto&) -> const int& { return result; }) == &result);
    }
    Schema schema{Field::Int("items").array().min_elements(1),
                  Field::Table("child", Schema{Field::Int("value")})};
    schema.add_validator(
        [&](const Config& config)
        {
            CHECK(config.at("items").visit(category) == "array");
            CHECK(config.at("child").visit(category) == "table");
            config.at("items").visit(
                [&](const auto& storage)
                {
                    if constexpr (std::is_same_v<std::remove_cvref_t<decltype(storage)>,
                                                 ArrayValue>)
                        CHECK(&storage == &config.at("items").get<ArrayValue>());
                });
        });
    const Config config(
        make_table({{"items", std::vector<int>{1}}, {"child", make_table_value({{"value", 2}})}}),
        schema);
    CHECK(config.get<std::vector<int>>("items") == std::vector<int>{1});
    CHECK(config.get<Config>("child").get<int>("value") == 2);
}

TEST_CASE("Moving a parent into its descendant is rejected without changing either value")
{
    // Assigning an ancestor to its existing child would create shared ownership of itself.
    // Failure must preserve both values, while successful moves must leave a usable Null source.
    Value parent{ArrayValue{make_table_value({{"child", 42}})}};
    auto& descendant = parent.get<ArrayValue>().front().get<TableValue>().at("child");
    CHECK_THROWS_WITH_AS(descendant = std::move(parent), doctest::Contains("own descendant"),
                         Error);
    REQUIRE(parent.holds<ArrayValue>());
    CHECK(ValueView(descendant).as<int>() == 42);

    Value moved(std::move(parent));
    CHECK(parent.holds<Null>());
    CHECK(moved.holds<ArrayValue>());
    parent = std::move(moved);
    CHECK(moved.holds<Null>());
}

TEST_CASE("Null C strings are rejected at conversion and declaration boundaries")
{
    // These entry points must report a library error before a null pointer reaches std::string.
    const char* text = nullptr;
    CHECK_THROWS_WITH_AS(to_value(text), doctest::Contains("null"), Error);
    CHECK_THROWS_WITH_AS(Field::String("text").default_value(text), doctest::Contains("null"),
                         Error);
    CHECK_THROWS_WITH_AS(Field::String("text").allowed_values({"valid", text}),
                         doctest::Contains("null"), Error);
}

TEST_CASE("Moving a descendant value into its parent preserves owned storage")
{
    Value table = make_table_value({{"child", std::string(128, 'x')}});
    table = std::move(table.get<TableValue>().at("child"));
    CHECK(ValueView(table).as<std::string>() == std::string(128, 'x'));

    Value array{ArrayValue{to_value(42)}};
    array = std::move(array.get<ArrayValue>().front());
    CHECK(ValueView(array).as<int>() == 42);

    Value nested = make_table_value({{"child", std::vector<int>{1, 2}}});
    nested = std::move(nested.get<TableValue>().at("child"));
    CHECK(ValueView(nested).as<std::vector<int>>() == std::vector<int>{1, 2});

    Value deep{ArrayValue{make_table_value({{"child", std::string(128, 'y')}})}};
    deep = std::move(deep.get<ArrayValue>().front().get<TableValue>().at("child"));
    CHECK(ValueView(deep).as<std::string>() == std::string(128, 'y'));

    auto& alias = deep;
    deep = std::move(alias);
    CHECK(ValueView(deep).as<std::string>() == std::string(128, 'y'));
}

TEST_CASE_TEMPLATE("Character integers support checked conversion and defaults", T, char,
                   signed char, unsigned char, wchar_t, char8_t, char16_t, char32_t)
{
    for (const T input : {std::numeric_limits<T>::lowest(), T{42}, std::numeric_limits<T>::max()})
    {
        const auto raw = to_value(input);
        CHECK(ValueView(raw).as<std::int64_t>() == static_cast<std::int64_t>(input));
        CHECK(ValueView(raw).as<T>() == input);
        const Config config({}, Schema{Field::Int("value").default_value(input)});
        CHECK(config.get<T>("value") == input);
    }
    const auto too_small =
        to_value(static_cast<std::int64_t>(std::numeric_limits<T>::lowest()) - 1);
    const auto too_large = to_value(static_cast<std::int64_t>(std::numeric_limits<T>::max()) + 1);
    CHECK_THROWS_AS(ValueView(too_small).as<T>(), Error);
    CHECK_THROWS_AS(ValueView(too_large).as<T>(), Error);
}

TEST_CASE("Tensor indexing rejects coordinate narrowing and offset overflow")
{
    const auto max = std::numeric_limits<std::size_t>::max();
    const Tensor<int, 2> oversized({max, 2}, {42});
    CHECK_THROWS_WITH_AS(oversized(max / 2 + 1, 0), doctest::Contains("overflows"), Error);

    const Tensor<int, 1> tensor({1}, {42});
    CHECK(tensor(0) == 42);
    CHECK_THROWS_AS(tensor(-1), Error);
    CHECK_THROWS_AS(tensor(max), Error);
    const auto check_wide = [&]<typename Index>()
    {
        if constexpr (std::is_integral_v<Index> &&
                      std::numeric_limits<Index>::digits > std::numeric_limits<std::size_t>::digits)
        {
            const auto outside = static_cast<Index>(max) + 1;
            CHECK_THROWS_AS(tensor(outside), Error);
        }
    };
    check_wide.template operator()<std::uint64_t>();
#ifdef __SIZEOF_INT128__
    check_wide.template operator()<unsigned __int128>();
#endif
}
