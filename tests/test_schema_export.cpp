#include <doctest/doctest.h>
#include <tiny_schema++/tiny_schema.hpp>

using namespace tiny_schema;

TEST_CASE("Scalar default encodings reject containers but preserve every scalar kind")
{
    // Edited exports must agree with the Python decoder without losing Any's nonfinite defaults.
    const auto meta = exported_schema_schema();
    for (const Value& value : {to_value(1), to_value(1.5), to_value(true), to_value("text"),
                               to_value(std::numeric_limits<double>::infinity()),
                               to_value(-std::numeric_limits<double>::infinity()),
                               to_value(std::numeric_limits<double>::quiet_NaN())})
    {
        const auto raw = export_schema(Schema{Field::Any("sample").default_value(value)});
        CHECK_NOTHROW(Config(raw, meta));
    }
    for (const Value& invalid : {Value{ArrayValue{}}, Value{TableValue{}}, Value{Null{}}})
    {
        auto raw = export_schema(Schema{Field::Any("sample").default_value(1)});
        raw.at("fields")
            .get<ArrayValue>()[0]
            .get<TableValue>()
            .at("default_value")
            .get<TableValue>()
            .at("value") = invalid;
        try
        {
            Config checked(raw, meta);
            FAIL("a Scalar encoding must reject a non-scalar payload");
        }
        catch (const Error& error)
        {
            const auto message = format_error(error);
            CHECK(message.find("fields[0].default_value") != std::string::npos);
            CHECK(message.find("value") != std::string::npos);
            if (!invalid.holds<Null>())
                CHECK(message.find("requires 'value' to be a scalar") != std::string::npos);
        }
    }
}

TEST_CASE("Export schema factory results have independent mutable definitions")
{
    auto first = exported_schema_schema();
    auto second = exported_schema_schema();
    auto& fields = first.definitions.at("field")->fields;
    fields.push_back(Field::String("injected"));
    // Test deeper pointers too, not just the definitions map itself.
    first.definitions.at("type")->tagged->alternatives.at("Int")->fields.push_back(
        Field::Bool("injected"));
    const auto exported = export_schema(Schema{Field::Int("value")});
    CHECK_THROWS_AS(Config(exported, first), Error);
    CHECK_NOTHROW(Config(exported, second));
    CHECK_NOTHROW(Config(exported, exported_schema_schema()));
}

TEST_CASE("Schema exports preserve metadata and enforce format versions at every schema level")
{
    int calls = 0;
    Schema source{Field::Int("value").label("Value").description("A documented value."),
                  Field::Table("child", Schema{Field::Bool("enabled")})};
    source.add_validator([&](const Config&) { ++calls; });
    auto raw = export_schema(source);
    const auto meta = exported_schema_schema();
    const Config exported(raw, meta);
    const auto fields = exported.get<std::vector<Config>>("fields");
    CHECK(fields[0].get<std::string>("label") == "Value");
    CHECK(fields[0].get<std::string>("description") == "A documented value.");
    CHECK_FALSE(fields[1].contains("label"));
    CHECK_FALSE(fields[1].contains("description"));
    CHECK(exported.get<std::int64_t>("format_version") == exported_schema_format_version);
    CHECK(calls == 0);
    CHECK_FALSE(raw.contains("validators"));

    auto& child = raw.at("fields")
                      .get<ArrayValue>()[1]
                      .get<TableValue>()
                      .at("type")
                      .get<TableValue>()
                      .at("schema")
                      .get<TableValue>();
    CHECK(std::get<std::int64_t>(child.at("format_version").get<Scalar>()) ==
          exported_schema_format_version);
    SUBCASE("Missing root version")
    {
        raw.erase("format_version");
    }
    SUBCASE("Unsupported root version")
    {
        raw.at("format_version") = to_value(exported_schema_format_version + 1);
    }
    SUBCASE("Missing nested version")
    {
        child.erase("format_version");
    }
    SUBCASE("Unsupported nested version")
    {
        child.at("format_version") = to_value(exported_schema_format_version + 1);
    }
    CHECK_THROWS_AS(Config(raw, meta), Error);
}

TEST_CASE("Export validation describes structure rather than schema semantics")
{
    const Schema invalid{Field::Int("value").default_value("not an integer"),
                         Field::Table("child", Schema::ref("missing")).optional()};
    CHECK_THROWS_AS(invalid.validate(), Error);
    CHECK_NOTHROW(Config(export_schema(invalid), exported_schema_schema()));
}

TEST_CASE("Export rejects concrete pointer cycles but permits repeated shared children")
{
    auto node = std::make_shared<Schema>();
    node->fields = {Field::Int("value"),
                    Field("children", Type::array(Type::table(node))).default_empty()};
    CHECK_NOTHROW(node->validate());
    CHECK_NOTHROW(Config(make_table({{"value", 1}}), *node));
    CHECK_THROWS_WITH_AS(export_schema(*node), doctest::Contains("concrete schema pointers"),
                         Error);
    // Break the intentionally constructed ownership cycle after testing it.
    node->fields.clear();

    auto child = std::make_shared<Schema>(Schema{Field::Int("value")});
    const Schema shared{Field("left", Type::table(child)), Field("right", Type::table(child))};
    CHECK_NOTHROW(Config(export_schema(shared), exported_schema_schema()));
}

TEST_CASE("Validation and export reject cyclic array types and element metadata")
{
    SUBCASE("Array type back edge")
    {
        auto type = Type::array(Type::any());
        auto element = type.get<ArrayType>().element_type;
        *element = type;
        Schema schema;
        SUBCASE("Named field")
        {
            schema.fields.emplace_back("values", type);
        }
        SUBCASE("Extra-entry type")
        {
            schema.allow_extra_entries = true;
            schema.extra_entry_type = type;
        }
        CHECK_THROWS_WITH_AS(schema.validate(), doctest::Contains("owning pointer cycle"), Error);
        CHECK_THROWS_WITH_AS(export_schema(schema), doctest::Contains("owning pointer cycle"),
                             Error);
        *element = Type::any();
    }
    SUBCASE("Element-field back edge")
    {
        auto element = std::make_shared<Field>(Field::Int(no_name).array());
        element->m_array_element_field = element;
        Schema schema{Field::Int("values").array()};
        schema.fields[0].m_array_element_field = element;
        CHECK_THROWS_WITH_AS(schema.validate(), doctest::Contains("owning pointer cycle"), Error);
        CHECK_THROWS_WITH_AS(export_schema(schema), doctest::Contains("owning pointer cycle"),
                             Error);
        element->m_array_element_field.reset();
    }
}

TEST_CASE("Null schema pointers produce errors at declaration and export boundaries")
{
    CHECK_THROWS_WITH_AS(Type::tagged("kind", {{"missing", nullptr}}),
                         doctest::Contains("non-null schema"), Error);
    Schema schema;
    SUBCASE("Mutated tagged alternative")
    {
        schema = Schema::Tagged("kind", {{"missing", Schema{}}});
        schema.tagged->alternatives.at("missing").reset();
    }
    SUBCASE("Named definition")
    {
        schema.definitions.emplace("missing", nullptr);
    }
    CHECK_THROWS_AS(schema.validate(), Error);
    CHECK_THROWS_WITH_AS(export_schema(schema), doctest::Contains("non-null schema"), Error);
}

TEST_CASE("Schema default encoding preserves nulls and scalar kinds through TOML")
{
    const Value complex = make_table_value(
        {{"null", Value{Null{}}},
         {"items", ArrayValue{Value{Null{}}, to_value(false), to_value(3), to_value(1.5)}},
         {"kind", "Null"},  // Application keys cannot be confused with encoding metadata.
         {"empty_array", ArrayValue{}},
         {"empty_table", TableValue{}}});
    const Schema source{
        Field::Any("null").default_value(Value{Null{}}),
        Field::Any("complex").default_value(complex),
        Field::Any("nonfinite").default_value(std::numeric_limits<double>::infinity()),
        Field::Any("required")};
    source.validate();
    const Config exported(export_schema(source), exported_schema_schema());
    const auto text = tiny_schema::toml::to_string(exported);
    const Config restored(tiny_schema::toml::to_raw_parameters(::toml::parse(text)),
                          exported_schema_schema());
    const auto fields = restored.get<std::vector<Config>>("fields");
    CHECK(fields[0].get<Config>("default_value").get<std::string>("kind") == "Null");
    const auto table = fields[1].get<Config>("default_value");
    CHECK(table.get<std::string>("kind") == "Table");
    const auto entries = table.get<Config>("entries");
    CHECK(entries.get<Config>("null").get<std::string>("kind") == "Null");
    CHECK(entries.get<Config>("kind").get<std::string>("value") == "Null");
    CHECK(entries.get<Config>("empty_array").get<std::vector<Config>>("items").empty());
    CHECK(entries.get<Config>("empty_table").get<Config>("entries").values().empty());
    const auto items = entries.get<Config>("items").get<std::vector<Config>>("items");
    REQUIRE(items.size() == 4);
    CHECK(items[0].get<std::string>("kind") == "Null");
    CHECK_FALSE(items[1].get<bool>("value"));
    CHECK(items[2].get<int>("value") == 3);
    CHECK(items[3].get<double>("value") == 1.5);
    CHECK(fields[2].get<Config>("default_value").get<double>("value") ==
          std::numeric_limits<double>::infinity());
    CHECK_FALSE(fields[3].contains("default_value"));
}
