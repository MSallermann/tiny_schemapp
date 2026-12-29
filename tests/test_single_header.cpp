#include <cstdint>

#include <tiny_schema.hpp>

int main()
{
    using namespace tiny_schema;

    static_assert(
        tiny_schema::detail::is_numeric_kind(tiny_schema::detail::raw_single_to_kind(Scalar{1.0})));
    static_assert(detail::tensor_element_count(std::array<std::size_t, 2>{2, 3}) == 6);
    static_assert([] { return Tensor<int, 1>({2}, {3, 4})(1); }() == 4);

    Schema schema{Field::Int("count")};
    schema.add_validator(
        [](const Config& config)
        {
            if (config.get<int>("count") != 1)
                throw Error("Expected count to be one");
        });
    const TableValue raw = tiny_schema::toml::to_raw_parameters(::toml::parse("count = 1"));
    const Config config(raw, schema);
    const auto table = tiny_schema::toml::to_table(config);
    const auto updated = config.with_values({{"count", 2}}, Schema{Field::Int("count")});
    if (updated.get<int>("count") != 2 || config.get<int>("count") != 1)
        return 1;
    auto tagged = Schema::Tagged("kind", {{"counted", Schema{Field::Int("count")}}});
    tagged.add_case("empty", Schema{});
    const Config empty(make_table({{"kind", "empty"}}), tagged);
    if (empty.get<std::string>("kind") != "empty")
        return 1;
    const Config root(make_table({{"kind", "counted"}, {"count", 2}}), tagged);
    if (root.get<int>("count") != 2)
        return 1;
    const Config children(make_table({{"child", root}}), Schema{Field::Table("child", tagged)});
    const auto counts = make_converter<std::unique_ptr<int>>(
        [](ValueView view) { return std::make_unique<int>(view.as<Config>().get<int>("count")); },
        [](const std::unique_ptr<int>& value) { return make_table_value({{"count", *value}}); });
    if (*children.get<std::unique_ptr<int>>("child", counts) != 2)
        return 1;
    if (children.get<Config>("child").get<int>("count") != 2)
        return 1;
    const int buffer[]{1, 2, 3, 4};
    const auto raw_tensor = make_tensor(std::span{buffer}, std::array<std::size_t, 2>{2, 2});
    const auto tensor = ValueView(raw_tensor).as<Tensor<int, 2>>();
    const auto saved_tensor = to_value(tensor);
    if (ValueView(saved_tensor).as<Tensor<int, 2>>()(1, 1) != 4)
        return 1;
    const Config matrix(make_table({{"matrix", tensor}}),
                        Schema{Field::Int("matrix").tensor({2, 2})});
    if (matrix.get<Tensor<int, 2>>("matrix")(1, 1) != 4)
        return 1;

    struct Count
    {
        int value;
    };
    auto count = bind<Count>()
                     .field(Field::Int("count"), &Count::value)
                     .add_validator(
                         [](const Config& value)
                         {
                             if (value.get<int>("count") < 0)
                                 throw Error("count must be nonnegative");
                         });
    const Config wrapped(make_table({{"wrapped", count.write(Count{3})}}),
                         Schema{Field::Table("wrapped", count.schema())});
    if (wrapped.get<Count>("wrapped", count).value != 3 ||
        wrapped["wrapped"].as_table()["count"].as<int>() != 3)
        return 1;

    return table["count"].value<std::int64_t>() == 1 && config.get<int>("count") == 1 ? 0 : 1;
}
