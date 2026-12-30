#include <doctest/doctest.h>
#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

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
        raw.at("format_version") = to_value(2);
    }
    SUBCASE("Missing nested version")
    {
        child.erase("format_version");
    }
    SUBCASE("Unsupported nested version")
    {
        child.at("format_version") = to_value(2);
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
