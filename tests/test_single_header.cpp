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
    const Schema nested_schema{Field::Table("child", schema)};
    auto detached = nested_schema.deep_copy();
    detached.fields[0].m_type.get<TableType>().schema->fields[0].default_value(2);
    if (nested_schema.fields[0].m_type.get<TableType>().schema->fields[0].m_default_value)
        return 1;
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
        explicit Count(int value) : value(value) {}
        int value;
    };
    const auto derived_count =
        bind<Count>()
            .initialize([](const Config&) { return Count{0}; })
            .field(Field::Int("legacy_count").optional())
            .field(Field::Int("count").optional(),
                   member(&Count::value)
                       .load_from(
                           [](TableView input)
                           {
                               return input[input.contains("count") ? "count" : "legacy_count"]
                                   .as<int>();
                           }));
    const Config legacy_count(make_table({{"legacy_count", 5}}), derived_count.schema());
    const auto resolved_count = derived_count.from_config(legacy_count);
    if (resolved_count.value != 5 || derived_count.to_config(resolved_count).get<int>("count") != 5)
        return 1;
    auto count = bind<Count>()
                     .initialize([](const Config&) { return Count{0}; })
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

    const Schema node{Field::Int("value"), Field::Array("children", Schema::self).default_empty(),
                      Field::Table("next", Schema::self).optional()};
    const Config tree(make_table({{"value", 1}, {"next", make_table_value({{"value", 2}})}}), node);
    if (tree.get<Config>("next").get<int>("value") != 2 ||
        !tree.get<Config>("next").get<std::vector<Config>>("children").empty())
        return 1;
    const Config exported(export_schema(node), exported_schema_schema());
    const auto meta = exported_schema_schema();
    const Config exported_meta(export_schema(meta), meta);
    const auto named = Schema::Definitions(
        "node", {{"node", Schema{Field::Int("value"),
                                 Field::Array("children", Schema::ref("node")).default_empty()}}});
    const Config named_tree(make_table({{"value", 1}}), named);
    if (!named_tree.get<std::vector<Config>>("children").empty())
        return 1;

    struct Node
    {
        int value = 0;
        std::vector<Node> children;
    };
    const auto node_binding = bind<Node>(named.definition("node"))
                                  .field("value", &Node::value)
                                  .field("children", &Node::children);
    const auto deferred = defer_converter<Node>([&]() -> const auto& { return node_binding; });
    const auto node_value = to_value(Node{1, {{2, {}}}}, deferred);
    if (ValueView(node_value).as<Node>(deferred).children.front().value != 2)
        return 1;

    const Schema flexible{Field::Any("payload"), Field::Number("number").min(0),
                          Field::Scalar("choices").array()};
    const Config choices(make_table({{"payload", make_table_value({{"nested", true}})},
                                     {"number", 0.5},
                                     {"choices", ArrayValue{to_value(1), to_value("auto")}}}),
                         flexible);
    if (choices.get<double>("number") != 0.5 ||
        choices.get<std::vector<Scalar>>("choices").size() != 2)
        return 1;
    const Config exported_flexible(export_schema(flexible), meta);

    try
    {
        Schema{Field::Table("next", Schema::self)}.validate();
        return 1;
    }
    catch (const Error&)
    {
    }

    struct Options
    {
        int offset;
    };
    const Options options{10};
    const auto context_conversion =
        make_converter<int>([](ValueView input, const ReadContext& context)
                            { return input.as<int>() + context.get_if<Options>()->offset; },
                            [](int value, const WriteContext& context)
                            { return to_value(value - context.get_if<Options>()->offset); });
    const auto encoded = to_value(std::vector{11, 12}, context_conversion, WriteContext{options});
    if (ValueView(encoded).as<std::vector<int>>(context_conversion, ReadContext{options})[1] != 12)
        return 1;

    return table["count"].value<std::int64_t>() == 1 && config.get<int>("count") == 1 ? 0 : 1;
}
