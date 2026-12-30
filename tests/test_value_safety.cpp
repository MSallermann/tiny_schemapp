#include <doctest/doctest.h>
#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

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
