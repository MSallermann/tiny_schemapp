#include <doctest/doctest.h>

#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

TEST_CASE("Deep copies detach shared tables and nested array types")
{
    auto child = std::make_shared<Schema>(Schema{Field::Int("count").default_value(1)});
    const auto rows = Type::array(Type::array(Type::table(child), 1), 1, true);
    Schema original{Field{"left", Type::table(child)}.default_empty(),
                    Field{"right", Type::table(child)}.default_empty(),
                    Field{"rows", rows}.optional(), Field{"other_rows", rows}.optional()};
    original.definitions.emplace("child", child);
    auto copy = original.deep_copy();
    const auto copied_child = copy.fields[0].m_type.get<TableType>().schema;
    CHECK(copied_child != child);
    CHECK(copy.fields[1].m_type.get<TableType>().schema == copied_child);
    CHECK(copy.definitions.at("child") == copied_child);

    const auto& copied_rows = copy.fields[2].m_type.get<ArrayType>();
    CHECK(copied_rows.element_type != rows.get<ArrayType>().element_type);
    CHECK(copied_rows.element_type == copy.fields[3].m_type.get<ArrayType>().element_type);
    CHECK(copied_rows.rectangular);
    CHECK(copied_rows.exact_elements == 1);
    const auto& copied_inner = copied_rows.element_type->get<ArrayType>();
    CHECK(copied_inner.element_type !=
          rows.get<ArrayType>().element_type->get<ArrayType>().element_type);
    CHECK(copied_inner.exact_elements == 1);
    CHECK(copied_inner.element_type->get<TableType>().schema == copied_child);

    copied_child->fields[0].default_value(2);
    CHECK(Config({}, original).get<Config>("left").get<int>("count") == 1);
    const Config config(make_table({{"rows", ArrayValue{ArrayValue{TableValue{}}}}}), copy);
    CHECK(config.get<Config>("left").get<int>("count") == 2);
    CHECK(config.get<Config>("right").get<int>("count") == 2);
    CHECK(config["rows"].as_array()[0].as_array()[0].as_table()["count"].as<int>() == 2);
    CHECK_THROWS_AS(Config(make_table({{"rows", ArrayValue{}}}), copy), Error);

    // Ordinary copying continues to share nested declarations.
    auto shallow = original;
    shallow.fields[0].m_type.get<TableType>().schema->fields[0].default_value(3);
    CHECK(Config({}, original).get<Config>("right").get<int>("count") == 3);
    CHECK(Config({}, copy).get<Config>("right").get<int>("count") == 2);
}

TEST_CASE("Deep copies detach tagged alternatives in schemas and type descriptors")
{
    const auto tagged =
        Schema::Tagged("kind", {{"counted", {Field::Int("count").default_value(1)}}});
    const auto& alternatives = tagged.tagged->alternatives;
    const Schema original{Field{"direct", Type::tagged("kind", alternatives)},
                          Field::Table("nested", tagged)};
    auto copy = original.deep_copy();
    const auto direct = copy.fields[0].m_type.get<TaggedTableType>().alternatives.at("counted");
    const auto nested = copy.fields[1].m_type.get<TableType>().schema;
    CHECK(nested != original.fields[1].m_type.get<TableType>().schema);
    CHECK(direct != alternatives.at("counted"));
    CHECK(nested->tagged->alternatives.at("counted") == direct);
    direct->fields[1].default_value(2);

    const auto raw = make_table({{"direct", make_table({{"kind", "counted"}})},
                                 {"nested", make_table({{"kind", "counted"}})}});
    const Config config(raw, copy);
    CHECK(config.get<Config>("direct").get<int>("count") == 2);
    CHECK(config.get<Config>("nested").get<int>("count") == 2);
    CHECK(Config(raw, original).get<Config>("direct").get<int>("count") == 1);
}

TEST_CASE("Deep copies detach constrained element fields and both extra entry policies")
{
    auto items = Field::Array("items", Field::Int(no_name).min(0)).array(1);
    Schema original{items, Field::Map("named", Schema{Field::Int("count").default_value(1)})};
    original.allow_extra_entries = true;
    items.m_name.clear();
    items.m_unnamed = true;
    original.extra_entry_field = items;

    auto copy = original.deep_copy();
    const auto element = copy.fields[0].m_array_element_field;
    REQUIRE(element);
    CHECK(element != original.fields[0].m_array_element_field);
    CHECK(element == copy.extra_entry_field->m_array_element_field);
    CHECK(element->m_array_element_field !=
          original.fields[0].m_array_element_field->m_array_element_field);
    element->m_array_element_field->min(-1);

    const auto map = copy.fields[1].m_type.get<TableType>().schema;
    const auto entry = map->extra_entry_type->get<TableType>().schema;
    entry->fields[0].default_value(2);
    const auto raw = make_table({{"items", std::vector<std::vector<int>>{{-1}}},
                                 {"extra", std::vector<std::vector<int>>{{-1}}},
                                 {"named", make_table({{"first", TableValue{}}})}});
    const Config config(raw, copy);
    CHECK(config.get<Config>("named").get<Config>("first").get<int>("count") == 2);
    CHECK_THROWS_AS(Config(raw, original), Error);

    auto nonnegative = raw;
    nonnegative["items"] = to_value(std::vector<std::vector<int>>{{0}});
    nonnegative["extra"] = to_value(std::vector<std::vector<int>>{{0}});
    CHECK(
        Config(nonnegative, original).get<Config>("named").get<Config>("first").get<int>("count") ==
        1);
}

TEST_CASE("Deep copies preserve named namespaces and symbolic recursion after the source dies")
{
    std::weak_ptr<Schema> original_node;
    auto copy = [&]
    {
        const auto inner =
            Schema::Definitions("node", {{"node",
                                          {Field::String("label").default_value("inner"),
                                           Field::Table("next", Schema::ref("node")).optional()}}});
        auto original = Schema::Definitions(
            "root",
            {{"root", {Field::Table("tree", Schema::ref("node")), Field::Table("inner", inner)}},
             {"node",
              {Field::Int("count").default_value(1),
               Field::Table("next", Schema::ref("node")).optional(),
               Field::Array("children", Schema::self).default_empty()}}});
        original_node = original.definitions.at("node");
        auto result = original.deep_copy();
        CHECK(result.definitions.at("node") != original.definitions.at("node"));
        result.definitions.at("node")->fields[0].default_value(2);
        CHECK(Config({}, original.definition("node")).get<int>("count") == 1);
        return result;
    }();
    CHECK(original_node.expired());
    const auto moved = std::move(copy);
    const Config config(
        make_table(
            {{"tree", make_table({{"next", TableValue{}}, {"children", ArrayValue{TableValue{}}}})},
             {"inner", make_table({{"next", TableValue{}}})}}),
        moved);
    const auto tree = config.get<Config>("tree");
    CHECK(tree.get<int>("count") == 2);
    CHECK(tree.get<Config>("next").get<int>("count") == 2);
    CHECK(tree.get<std::vector<Config>>("children")[0].get<int>("count") == 2);
    CHECK(config.get<Config>("inner").get<Config>("next").get<std::string>("label") == "inner");
}

TEST_CASE("Deep copies resolve root self references against their own fields")
{
    const Schema original{Field::Int("count").default_value(1),
                          Field::Table("next", Schema::self).optional()};
    auto copy = original.deep_copy();
    copy.fields[0].default_value(2);
    const auto raw = make_table({{"next", TableValue{}}});
    CHECK(Config(raw, copy).get<Config>("next").get<int>("count") == 2);
    CHECK(Config(raw, original).get<Config>("next").get<int>("count") == 1);
}

TEST_CASE("Deep copies own defaults and metadata and copy validators without running them")
{
    Schema original{Field::Any("data")
                        .label("Data")
                        .description("Application values")
                        .default_value(make_table_value({{"items", std::vector<int>{1}}}))};
    int observed = 0;
    auto shared_calls = std::make_shared<int>(0);
    original.add_validator(
        [calls = 0, &observed, shared_calls](const Config&) mutable
        {
            observed = ++calls;
            ++*shared_calls;
        });
    auto copy = original.deep_copy();
    CHECK(observed == 0);
    CHECK(*shared_calls == 0);
    CHECK(copy.fields[0].m_label == "Data");
    CHECK(copy.fields[0].m_description == "Application values");
    copy.fields[0].m_default_value->get<TableValue>().at("items").get<ArrayValue>()[0] =
        to_value(2);

    CHECK(Config({}, original).get<Config>("data").get<std::vector<int>>("items")[0] == 1);
    CHECK(observed == 1);
    CHECK(Config({}, copy).get<Config>("data").get<std::vector<int>>("items")[0] == 2);
    CHECK(observed == 1);       // The callback's value capture was independently copied.
    CHECK(*shared_calls == 2);  // Its pointer capture still refers to the same counter.
}

TEST_CASE("Deep copies do not validate or repair incomplete declarations")
{
    Schema original{Field::Int("duplicate"), Field::Int("duplicate"),
                    Field{"tagged", Type::tagged("kind", {{"unfinished", nullptr}})}};
    original.definitions.emplace("unfinished", nullptr);
    const auto copy = original.deep_copy();
    CHECK(copy.fields.size() == 3);
    CHECK_FALSE(copy.definitions.at("unfinished"));
    CHECK_FALSE(copy.fields[2].m_type.get<TaggedTableType>().alternatives.at("unfinished"));
    CHECK_THROWS_AS(copy.validate(), Error);
}

TEST_CASE("Deep copies reject owning cycles without modifying their source")
{
    SUBCASE("Schema back edge")
    {
        auto schema = std::make_shared<Schema>();
        schema->fields.emplace_back("next", Type::table(schema));
        CHECK_THROWS_WITH_AS(schema->deep_copy(), doctest::Contains("owning pointer cycle"), Error);
        CHECK(schema->fields[0].m_type.get<TableType>().schema == schema);
        schema->fields.clear();  // Break the deliberately constructed ownership cycle.
    }
    SUBCASE("Array type back edge")
    {
        auto type = Type::array(Type::any());
        auto element = type.get<ArrayType>().element_type;
        *element = type;
        const Schema schema{Field{"values", type}};
        CHECK_THROWS_WITH_AS(schema.deep_copy(), doctest::Contains("Schema::self or Schema::ref()"),
                             Error);
        *element = Type::any();
    }
    SUBCASE("Constrained field back edge")
    {
        auto element = std::make_shared<Field>(Field::Int(no_name));
        element->m_array_element_field = element;
        Schema schema{Field::Int("values").array()};
        schema.fields[0].m_array_element_field = element;
        CHECK_THROWS_WITH_AS(schema.deep_copy(), doctest::Contains("owning pointer cycle"), Error);
        element->m_array_element_field.reset();
    }
}
