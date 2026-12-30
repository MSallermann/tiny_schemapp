#include <doctest/doctest.h>

#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

namespace
{
Value array_value(std::initializer_list<Value> values)
{
    return Value{ArrayValue{values}};
}
}  // namespace

TEST_CASE("Self references normalize tree children and optional successor tables")
{
    Schema node{Field::Int("value").min(0), Field::Array("children", Schema::self).default_empty(),
                Field::Table("next", Schema::self).optional()};
    std::vector<int> visited;
    node.add_validator([&](const Config& config) { visited.push_back(config.get<int>("value")); });
    CHECK_NOTHROW(node.validate());
    CHECK(visited.empty());

    const auto raw = make_table({{"value", 1},
                                 {"children", array_value({make_table_value({{"value", 2}}),
                                                           make_table_value({{"value", 3}})})},
                                 {"next", make_table_value({{"value", 4}})}});
    const Config config(raw, node);
    CHECK(visited == std::vector<int>{2, 3, 4, 1});
    const auto children = config.get<std::vector<Config>>("children");
    REQUIRE(children.size() == 2);
    CHECK(children[0].get<std::vector<Config>>("children").empty());
    CHECK_FALSE(children[0].contains("next"));
    CHECK(config.get<Config>("next").get<int>("value") == 4);
    CHECK_FALSE(raw.at("children").get<ArrayValue>()[0].get<TableValue>().contains("children"));

    auto invalid = raw;
    invalid.at("children").get<ArrayValue>()[1].get<TableValue>().at("value") = to_value(-1);
    visited.clear();
    CHECK_THROWS_WITH_AS(Config(invalid, node, "tree"), doctest::Contains("tree.children[1].value"),
                         Error);
    CHECK(visited == std::vector<int>{2, 4});
    invalid = raw;
    invalid.at("next") = to_value(1);
    CHECK_THROWS_WITH_AS(Config(invalid, node), doctest::Contains("next: expected a table"), Error);
}

TEST_CASE("Self references follow schema copies and survive the original lifetime")
{
    const auto copied = []
    {
        Schema original{Field::Int("value"),
                        Field::Array("children", Schema::self).default_empty()};
        auto copy = original;
        copy.fields.push_back(Field::String("label").default_value("copy"));
        const Config unchanged(make_table({{"value", 0}}), original);
        CHECK_FALSE(unchanged.contains("label"));
        return copy;
    }();
    auto movable = copied;
    const auto moved = std::move(movable);
    const Config config(
        make_table(
            {{"tree",
              make_table_value(
                  {{"value", 1}, {"children", array_value({make_table_value({{"value", 2}})})}})}}),
        Schema{Field::Table("tree", moved)});
    const auto tree = config.get<Config>("tree");
    CHECK(tree.get<std::string>("label") == "copy");
    CHECK(tree.get<std::vector<Config>>("children")[0].get<std::string>("label") == "copy");
}

TEST_CASE("Explicit nested schemas establish their own self scope")
{
    const Schema outer{
        Field::Int("value"), Field::Table("next", Schema::self).optional(),
        Field::Table("branch", {Field::String("label"),
                                Field::Array("children", Schema::self).default_empty()})
            .optional()};
    const Config config(
        make_table(
            {{"value", 1},
             {"next", make_table_value({{"value", 2}})},
             {"branch", make_table_value(
                            {{"label", "a"},
                             {"children", array_value({make_table_value({{"label", "b"}})})}})}}),
        outer);
    const auto branch = config.get<Config>("branch");
    CHECK(branch.get<std::vector<Config>>("children")[0].get<std::string>("label") == "b");
    CHECK(config.get<Config>("next").get<int>("value") == 2);
}

TEST_CASE("Nested arrays preserve self scope and enforce their own length constraints")
{
    const Schema node{Field::Int("value"),
                      Field::Array("rows", Schema::self).array().max_elements(2).default_empty()};
    const Config config(
        make_table({{"value", 1},
                    {"rows", array_value({array_value({make_table_value({{"value", 2}})})})}}),
        node);
    const auto rows = config.get<std::vector<std::vector<Config>>>("rows");
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].size() == 1);
    CHECK(rows[0][0].get<int>("value") == 2);
    CHECK(rows[0][0].get<std::vector<std::vector<Config>>>("rows").empty());
    CHECK_THROWS_WITH_AS(
        Config(make_table(
                   {{"value", 1},
                    {"rows", array_value({array_value({}), array_value({}), array_value({})})}}),
               node),
        doctest::Contains("at most 2 elements"), Error);
}

TEST_CASE("Tagged payloads and extra entry types resolve self in their containing schema")
{
    const auto tagged = Schema::Tagged(
        "kind",
        {{"node", Schema{Field::Int("value"), Field::Table("next", Schema::self).optional()}},
         {"empty", Schema{}}});
    const Config config(
        make_table({{"kind", "node"}, {"value", 1}, {"next", make_table_value({{"value", 2}})}}),
        tagged);
    CHECK(config.get<Config>("next").get<std::string>("kind") == "node");
    CHECK_THROWS_AS(Config(make_table({{"kind", "node"},
                                       {"value", 1},
                                       {"next", make_table_value({{"kind", "empty"}})}}),
                           tagged),
                    Error);

    Schema open;
    open.allow_extra_entries = true;
    open.extra_entry_type = Type::table(Schema::self);
    CHECK_NOTHROW(
        Config(make_table({{"a", make_table_value({{"b", make_table_value({})}})}}), open));
    CHECK_THROWS_WITH_AS(Config(make_table({{"a", make_table_value({{"b", 1}})}}), open),
                         doctest::Contains("a.b: expected a table"), Error);
}

TEST_CASE("Required self tables are rejected before input validation")
{
    const Schema node{Field::Int("value"), Field::Array("children", Schema::self).default_empty(),
                      Field::Table("bla", Schema::self)};
    CHECK_THROWS_WITH_AS(node.validate(),
                         doctest::Contains("Schema field 'bla' requires infinite recursion"),
                         Error);
    CHECK_THROWS_WITH_AS(Config({}, node), doctest::Contains("requires infinite recursion"), Error);

    const Schema nested{Field::Table("node", node).optional()};
    CHECK_THROWS_WITH_AS(nested.validate(), doctest::Contains("Schema field 'node.bla'"), Error);
    const auto tagged = Schema::Tagged("kind", {{"node", node}, {"empty", Schema{}}});
    CHECK_THROWS_WITH_AS(tagged.validate(), doctest::Contains("Schema field 'node.bla'"), Error);
}

TEST_CASE("Required recursive arrays must have an empty dimension or an optional field")
{
    const std::vector<Field> infinite{
        Field::Array("children", Schema::self).min_elements(1),
        Field::Table("children", Schema::self).array(2),
        Field::Table("children", Schema::self).array(1).array(2),
        Field::Table("children", Schema::self).array(1).array().min_elements(1)};
    for (const auto& field : infinite)
    {
        CAPTURE(field.m_name);
        CHECK_THROWS_WITH_AS((Schema{field}).validate(),
                             doctest::Contains("requires infinite recursion"), Error);
        auto optional = field;
        optional.optional();
        CHECK_NOTHROW((Schema{optional}).validate());
        CHECK_NOTHROW(Config({}, Schema{optional}));
    }

    const Schema empty_outer{Field::Table("children", Schema::self).array(2).array()};
    CHECK_NOTHROW(Config(make_table({{"children", array_value({})}}), empty_outer));
    const Schema empty_inner{Field::Array("children", Schema::self).array(2)};
    CHECK_NOTHROW(Config(
        make_table({{"children", array_value({array_value({}), array_value({})})}}), empty_inner));
    const Schema zero_inner{Field::Table("children", Schema::self).array(0).array(1)};
    CHECK_NOTHROW(Config(make_table({{"children", array_value({array_value({})})}}), zero_inner));
    const Schema min_outer{Field::Array("children", Schema::self).array().min_elements(1)};
    CHECK_NOTHROW(Config(make_table({{"children", array_value({array_value({})})}}), min_outer));
}

TEST_CASE("Defaults cannot terminate a mandatory self reference")
{
    const Schema chain{Field::Table("next", Schema::self).default_value(make_table_value({}))};
    CHECK_THROWS_WITH_AS(chain.validate(), doctest::Contains("requires infinite recursion"), Error);
    CHECK_THROWS_WITH_AS(Config({}, chain), doctest::Contains("requires infinite recursion"),
                         Error);

    const Schema optional{
        Field::Table("next", Schema::self).optional().default_value(make_table_value({}))};
    CHECK_THROWS_WITH_AS(optional.validate(), doctest::Contains("requires infinite recursion"),
                         Error);
}

TEST_CASE("Recursive default expansion is rejected while validating the schema")
{
    const Schema tree{
        Field::Array("children", Schema::self).default_value(array_value({make_table_value({})}))};
    CHECK_THROWS_WITH_AS(
        tree.validate(),
        doctest::Contains("children (default)[0].children: recursive default expansion"), Error);
    CHECK_THROWS_WITH_AS(Config(make_table({{"children", array_value({})}}), tree),
                         doctest::Contains("recursive default expansion"), Error);

    const Schema nested{Field::Table("tree", tree).default_value(make_table_value({}))};
    CHECK_THROWS_WITH_AS(nested.validate(), doctest::Contains("recursive default expansion"),
                         Error);

    const Schema optional{Field::Array("children", Schema::self)
                              .optional()
                              .default_value(array_value({make_table_value({})}))};
    CHECK_THROWS_WITH_AS(optional.validate(), doctest::Contains("recursive default expansion"),
                         Error);
}

TEST_CASE("Finite recursive defaults may terminate explicitly and repeat in sibling branches")
{
    const Schema tree{
        Field::Int("value").default_value(0),
        Field::Array("children", Schema::self)
            .default_value(array_value({make_table_value({{"children", array_value({})}})}))};
    CHECK_NOTHROW(tree.validate());
    const Config defaulted({}, tree);
    const auto leaves = defaulted.get<std::vector<Config>>("children");
    REQUIRE(leaves.size() == 1);
    CHECK(leaves[0].get<int>("value") == 0);
    CHECK(leaves[0].get<std::vector<Config>>("children").empty());

    const Config siblings(
        make_table({{"children", array_value({make_table_value({}), make_table_value({})})}}),
        tree);
    for (const auto& sibling : siblings.get<std::vector<Config>>("children"))
        CHECK(sibling.get<std::vector<Config>>("children").size() == 1);

    CHECK_THROWS_AS((Schema{Field::Table("next", Schema::self).default_value(1)}).validate(),
                    Error);
    CHECK_THROWS_AS(
        (Schema{Field::Array("children", Schema::self).default_value(array_value({to_value(1)}))})
            .validate(),
        Error);
    CHECK_THROWS_AS((Schema{Field::Table("next", Schema::self).min(1)}).validate(), Error);
}

TEST_CASE("Default termination checks preserve nested scope and do not run validators")
{
    int calls = 0;
    Schema child{Field::Array("children", Schema::self).default_empty()};
    child.add_validator([&](const Config&) { ++calls; });
    const auto tagged = Schema::Tagged("kind", {{"child", child}});
    const Schema schema{
        Field::Table("child", child).default_value(make_table_value({})),
        Field::Table("tagged", tagged).default_value(make_table_value({{"kind", "child"}})),
        Field::Map("map", child).default_value(make_table_value({{"a", make_table_value({})}}))};
    CHECK_NOTHROW(schema.validate());
    CHECK(calls == 0);
    CHECK_NOTHROW(Config({}, schema));
    CHECK(calls == 3);

    Schema open;
    open.allow_extra_entries = true;
    open.extra_entry_type = Type::table(Schema::self);
    const Schema default_map{Field::Table("map", open)
                                 .default_value(make_table_value(
                                     {{"a", make_table_value({{"b", make_table_value({})}})}}))};
    CHECK_NOTHROW(default_map.validate());
    CHECK_NOTHROW(Config({}, default_map));
}

TEST_CASE("Self exports as a marker and empty schema initializer overloads remain usable")
{
    const Schema node{Field::Int("value"), Field::Array("children", Schema::self).default_empty(),
                      Field::Table("next", Schema::self).optional()};
    const auto exported = export_schema(node);
    const auto& fields = exported.at("fields").get<ArrayValue>();
    const auto& array = fields[1].get<TableValue>().at("type").get<TableValue>();
    CHECK(std::get<std::string>(
              array.at("element_type").get<TableValue>().at("kind").get<Scalar>()) == "Self");
    const auto& table = fields[2].get<TableValue>().at("type").get<TableValue>();
    CHECK(table.size() == 1);
    CHECK(std::get<std::string>(table.at("kind").get<Scalar>()) == "Self");
    CHECK_NOTHROW(Config(exported, exported_schema_schema()));
    CHECK_NOTHROW(Config(export_schema(exported_schema_schema()), exported_schema_schema()));

    const Schema empty{Field::Table("table", {}), Field::Array("array", {})};
    CHECK_NOTHROW(Config(make_table({{"table", make_table_value({})},
                                     {"array", array_value({make_table_value({})})}}),
                         empty));
}

TEST_CASE("Exported field self references validate nested declarations and constraints")
{
    const auto meta = exported_schema_schema();
    auto exported =
        export_schema(Schema{Field::Array("matrix", Field::Int(no_name).array(2).min(0))});
    CHECK_NOTHROW(Config(exported, meta));

    auto& element = exported.at("fields")
                        .get<ArrayValue>()[0]
                        .get<TableValue>()
                        .at("array_element_field")
                        .get<TableValue>();
    SUBCASE("Required entries are checked")
    {
        element.erase("name");
    }
    SUBCASE("Scalar constraints are checked")
    {
        element.at("min") = to_value("invalid");
    }
    SUBCASE("Unknown entries are rejected")
    {
        element.emplace("unexpected", to_value(1));
    }
    CHECK_THROWS_WITH_AS(Config(exported, meta), doctest::Contains("fields[0].array_element_field"),
                         Error);
}

TEST_CASE("Named references and self use the same reference descriptor")
{
    static_assert(
        std::same_as<decltype(Schema::ref("node")), std::remove_cv_t<decltype(Schema::self)>>);
    CHECK_FALSE(Type::table(Schema::self).get<RefType>().name.has_value());
    CHECK(Type::table(Schema::ref("node")).get<RefType>().name == "node");

    const auto schema = Schema::Definitions(
        "branch", {{"branch", Schema{Field::Array("leaves", Schema::ref("leaf")).default_empty()}},
                   {"leaf", Schema{Field::Int("value").min(0),
                                   Field::Table("branch", Schema::ref("branch")).optional(),
                                   Field::Table("next", Schema::self).optional()}}});
    CHECK_NOTHROW(schema.validate());
    const auto raw = make_table(
        {{"leaves",
          array_value({make_table_value({{"value", 1},
                                         {"branch", make_table_value({})},
                                         {"next", make_table_value({{"value", 2}})}})})}});
    const Config config(raw, schema);
    const auto leaf = config.get<std::vector<Config>>("leaves")[0];
    CHECK(leaf.get<Config>("branch").get<std::vector<Config>>("leaves").empty());
    CHECK(leaf.get<Config>("next").get<int>("value") == 2);
    auto invalid = raw;
    invalid.at("leaves").get<ArrayValue>()[0].get<TableValue>().at("next") =
        make_table_value({{"value", -1}});
    CHECK_THROWS_WITH_AS(Config(invalid, schema), doctest::Contains("leaves[0].next.value"), Error);
}

TEST_CASE("Named collections preserve scope across nesting copies and moves")
{
    auto copy = []
    {
        const auto inner = Schema::Definitions(
            "node", {{"node", Schema{Field::Int("value"),
                                     Field::Table("next", Schema::ref("node")).optional()}}});
        const auto original = Schema::Definitions(
            "node", {{"node", Schema{Field::String("label"),
                                     Field::Map("children", Schema::ref("node"))
                                         .default_value(make_table_value({})),
                                     Field::Table("inner", inner).optional()}}});
        return Schema(original);
    }();
    const auto moved = std::move(copy);
    const Config config(
        make_table(
            {{"label", "root"},
             {"children", make_table_value({{"child", make_table_value({{"label", "child"}})}})},
             {"inner",
              make_table_value({{"value", 1}, {"next", make_table_value({{"value", 2}})}})}}),
        moved);
    CHECK(config.get<Config>("inner").get<Config>("next").get<int>("value") == 2);
    CHECK(config.get<Config>("children").get<Config>("child").get<std::string>("label") == "child");
}

TEST_CASE("Named references reject missing definitions and mandatory cycles before input")
{
    CHECK_THROWS_AS(Schema::ref(""), Error);
    CHECK_THROWS_AS(Schema::Definitions("missing", {{"node", Schema{}}}), Error);
    CHECK_THROWS_WITH_AS(
        (Schema{Field::Table("child", Schema::ref("missing")).optional()}).validate(),
        doctest::Contains("Unknown schema reference 'missing'"), Error);
    const auto missing = Schema::Definitions(
        "node",
        {{"node", Schema{Field::Array("children", Schema::ref("missing")).default_empty()}}});
    CHECK_THROWS_WITH_AS(missing.validate(), doctest::Contains("Unknown schema reference"), Error);

    const auto cycle =
        Schema::Definitions("a", {{"a", Schema{Field::Table("b", Schema::ref("b"))}},
                                  {"b", Schema{Field::Table("a", Schema::ref("a"))}}});
    CHECK_THROWS_WITH_AS(cycle.validate(), doctest::Contains("requires infinite recursion"), Error);
    CHECK_THROWS_WITH_AS(Config({}, cycle), doctest::Contains("requires infinite recursion"),
                         Error);
    const auto nonempty = Schema::Definitions(
        "node", {{"node", Schema{Field::Array("children", Schema::ref("node")).min_elements(1)}}});
    CHECK_THROWS_WITH_AS(nonempty.validate(), doctest::Contains("requires infinite recursion"),
                         Error);
}

TEST_CASE("Recursive named tagged alternatives can terminate in a different alternative")
{
    const auto expression = Schema::Definitions(
        "expression",
        {{"expression",
          Schema::Tagged(
              "kind", {{"number", Schema{Field::Int("value")}},
                       {"negate", Schema{Field::Table("operand", Schema::ref("expression"))}}})}});
    CHECK_NOTHROW(expression.validate());
    const Config config(
        make_table({{"kind", "negate"},
                    {"operand",
                     make_table_value(
                         {{"kind", "negate"},
                          {"operand", make_table_value({{"kind", "number"}, {"value", 3}})}})}}),
        expression);
    CHECK(config.get<Config>("operand").get<Config>("operand").get<int>("value") == 3);

    const auto infinite = Schema::Definitions(
        "expression",
        {{"expression",
          Schema::Tagged(
              "kind", {{"negate", Schema{Field::Table("operand", Schema::ref("expression"))}}})}});
    CHECK_THROWS_WITH_AS(infinite.validate(), doctest::Contains("requires infinite recursion"),
                         Error);
}

TEST_CASE("Default termination follows named references across definitions")
{
    const auto infinite = Schema::Definitions(
        "a", {{"a", Schema{Field::Array("bs", Schema::ref("b"))
                               .default_value(array_value({make_table_value({})}))}},
              {"b", Schema{Field::Array("as", Schema::ref("a"))
                               .default_value(array_value({make_table_value({})}))}}});
    CHECK_THROWS_WITH_AS(infinite.validate(), doctest::Contains("recursive default expansion"),
                         Error);

    const auto finite = Schema::Definitions(
        "a", {{"a", Schema{Field::Array("bs", Schema::ref("b"))
                               .default_value(array_value({make_table_value({})}))}},
              {"b", Schema{Field::Array("as", Schema::ref("a")).default_empty()}}});
    CHECK_NOTHROW(finite.validate());
    const Config config({}, finite);
    CHECK(config.get<std::vector<Config>>("bs")[0].get<std::vector<Config>>("as").empty());
}

TEST_CASE("The export schema expresses all structural recursion through references")
{
    const auto meta = exported_schema_schema();
    REQUIRE(meta.definitions.size() == 4);
    REQUIRE(meta.known_names().contains("format_version"));
    CHECK(meta.fields.front().m_name == "format_version");
    CHECK(meta.validators.empty());
    for (const auto& [name, definition] : meta.definitions) CHECK(definition->validators.empty());
    CHECK_NOTHROW(meta.validate());
    const auto exported_meta = export_schema(meta);
    CHECK_NOTHROW(Config(exported_meta, meta));
    const auto& definitions = exported_meta.at("definitions").get<TableValue>();
    CHECK(definitions.size() == 4);

    const auto source = Schema::Definitions(
        "node",
        {{"node",
          Schema{Field::Array("children", Schema::ref("node")).default_empty(),
                 Field::Table(
                     "payload",
                     Schema::Tagged(
                         "kind",
                         {{"matrix", Schema{Field::Int("values").array(2).array()}},
                          {"map", Schema{Field::Map("entries", Schema{Field::String("label")})}}}))
                     .optional()}}});
    auto exported = export_schema(source);
    CHECK_NOTHROW(Config(exported, meta));
    auto& reference = exported.at("fields")
                          .get<ArrayValue>()[0]
                          .get<TableValue>()
                          .at("type")
                          .get<TableValue>()
                          .at("element_type")
                          .get<TableValue>();
    CHECK(std::get<std::string>(reference.at("kind").get<Scalar>()) == "Ref");
    CHECK(std::get<std::string>(reference.at("name").get<Scalar>()) == "node");
    reference.erase("name");
    CHECK_THROWS_WITH_AS(Config(exported, meta),
                         doctest::Contains("fields[0].type.element_type.name"), Error);
}

TEST_CASE("Default expansion distinguishes shared declarations in independent namespaces")
{
    const Schema reusable{
        Field::Table(
            "payload",
            {Field::Table("child", Schema::ref("leaf")).default_value(make_table_value({}))})
            .default_value(make_table_value({}))};
    const auto inner = Schema::Definitions(
        "root", {{"root", reusable}, {"leaf", Schema{Field::Int("value").default_value(7)}}});
    const auto outer = Schema::Definitions("root", {{"root", reusable}, {"leaf", inner}});
    CHECK_NOTHROW(outer.validate());
    const Config config({}, outer);
    CHECK(config.get<Config>("payload")
              .get<Config>("child")
              .get<Config>("payload")
              .get<Config>("child")
              .get<int>("value") == 7);
}
