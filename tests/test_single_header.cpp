#include <cstdint>

#include <tiny_schema.hpp>

int main()
{
    using namespace tiny_schema;

    static_assert(is_numeric_kind(raw_single_to_kind(Scalar{1.0})));
    static_assert(detail::tensor_element_count(std::array<std::size_t, 2>{2, 3}) == 6);
    static_assert([] { return Tensor<int, 1>({2}, {3, 4})(1); }() == 4);

    Schema schema{Field::Int("count")};
    schema.add_validator(
        [](const Config& config)
        {
            if (config.get_single<int>("count") != 1)
                throw Error("Expected count to be one");
        });
    const TableValue raw = tiny_schema::toml::to_raw_parameters(::toml::parse("count = 1"));
    const Config config(raw, schema);
    const auto table = tiny_schema::toml::to_table(config);
    const auto updated = config.with_values({{"count", 2}}, Schema{Field::Int("count")});
    if (updated.get_single<int>("count") != 2 || config.get_single<int>("count") != 1)
        return 1;
    auto tagged = Schema::Tagged("kind", {{"counted", Schema{Field::Int("count")}}});
    tagged.add_case("empty", Schema{});
    const Config empty(make_table({{"kind", "empty"}}), tagged);
    if (empty.get_single<std::string>("kind") != "empty")
        return 1;
    const Config root(make_table({{"kind", "counted"}, {"count", 2}}), tagged);
    if (root.get_single<int>("count") != 2)
        return 1;
    const Config children(make_table({{"child", root}}), Schema{Field::Table("child", tagged)});
    const auto child_count =
        children.get_table("child", [](const Config& child)
                           { return std::make_unique<int>(child.get_single<int>("count")); });
    if (*child_count != 2)
        return 1;
    const auto validated_count = children.get_table(
        "child", tagged, [](const Config& child) { return child.get_single<int>("count"); });
    if (validated_count != 2)
        return 1;
    const int buffer[]{1, 2, 3, 4};
    const auto tensor = get_tensor<int, 2>(
        make_tensor(std::span{buffer}, std::array<std::size_t, 2>{2, 2}), "tensor");
    if (get_tensor<int, 2>(to_value(tensor), "tensor")(1, 1) != 4)
        return 1;

    const Config matrix(make_table({{"matrix", tensor}}),
                        Schema{Field::Int("matrix").tensor({2, 2})});
    if (matrix.get_tensor<int, 2>("matrix",
                                  [](const Tensor<int, 2>& value) { return value(1, 1); }) != 4)
        return 1;

    return table["count"].value<std::int64_t>() == 1 && config.get_single<int>("count") == 1 ? 0
                                                                                             : 1;
}
