#include <doctest/doctest.h>

#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

namespace
{
struct TreeNode
{
    int value = 0;
    std::vector<TreeNode> children;
};

auto tree_binding()
{
    return bind<TreeNode>()
        .field(Field::Int("value").min(0), &TreeNode::value)
        .field(Field::Array("children", Schema::self).default_empty(), &TreeNode::children);
}

struct TaggedTreeBase
{
    virtual ~TaggedTreeBase() = default;
    virtual std::string kind() const = 0;
};

struct TaggedTreeNode : TaggedTreeBase
{
    int value = 0;
    std::vector<TaggedTreeNode> children;

    std::string kind() const override
    {
        return "node";
    }
};

const RecordBinding<TaggedTreeNode>& tagged_tree_binding();

const RecordBinding<TaggedTreeNode>& tagged_tree_binding()
{
    static const auto binding = bind<TaggedTreeNode>()
                                    .field(Field::Int("value"), &TaggedTreeNode::value)
                                    .field(Field::Array("children", Schema::self).default_empty(),
                                           &TaggedTreeNode::children)
                                    .construct(
                                        [](const Config& config)
                                        {
                                            TaggedTreeNode node;
                                            node.value = config.get<int>("value");
                                            node.children = config.get<std::vector<TaggedTreeNode>>(
                                                "children", tagged_tree_binding());
                                            return node;
                                        });
    return binding;
}

struct Leaf;
struct Branch
{
    std::string label;
    std::vector<Leaf> leaves;
};
struct Leaf
{
    int weight = 0;
    std::vector<Branch> branches;
};

const Schema& forest_schema()
{
    static const auto schema = Schema::Definitions(
        "branch",
        {{"branch", Schema{Field::String("label"),
                           Field::Array("leaves", Schema::ref("leaf")).default_empty()}},
         {"leaf", Schema{Field::Int("weight").min(0),
                         Field::Array("branches", Schema::ref("branch")).default_empty()}}});
    return schema;
}

const RecordBinding<Branch>& branch_binding();
const RecordBinding<Leaf>& leaf_binding();

const RecordBinding<Branch>& branch_binding()
{
    static const auto binding =
        bind<Branch>(forest_schema())
            .field("leaves",
                   member(&Branch::leaves).convert_with(defer_converter<Leaf>(leaf_binding)))
            .field("label", &Branch::label);
    return binding;
}

const RecordBinding<Leaf>& leaf_binding()
{
    static const auto binding =
        bind<Leaf>(forest_schema().definition("leaf"))
            .field("weight", &Leaf::weight)
            .field("branches",
                   member(&Leaf::branches).convert_with(defer_converter<Branch>(branch_binding)));
    return binding;
}
}  // namespace

TEST_CASE("recursive bindings infer their own conversion without registration")
{
    const auto binding = tree_binding();
    const Value raw = make_table_value(
        {{"value", 1}, {"children", ArrayValue{make_table_value({{"value", 2}})}}});
    const auto root = binding.read(ValueView(raw));
    REQUIRE(root.children.size() == 1);
    CHECK(root.children.front().value == 2);
    CHECK(root.children.front().children.empty());
    const auto saved = binding.to_config(root);
    CHECK(saved.get<std::vector<TreeNode>>("children", binding).front().value == 2);
    CHECK(binding.from_config(saved).children.front().value == 2);

    auto copy = binding;
    auto moved = std::move(copy);
    moved.add_validator(
        [](const Config& config)
        {
            if (config.get<int>("value") == 2)
                throw Error("second node rejected");
        });
    CHECK_THROWS_WITH_AS(moved.to_config(root), doctest::Contains("second node rejected"), Error);
    CHECK_NOTHROW(binding.to_config(root));
    CHECK_THROWS_WITH_AS(binding.to_config(TreeNode{1, {{-1, {}}}}), doctest::Contains("value"),
                         Error);

    CHECK_THROWS_AS(
        bind<TreeNode>()
            .field(Field::Int("value"), &TreeNode::value)
            .field(Field::Array("children", Schema::self).min_elements(1), &TreeNode::children),
        Error);
}

TEST_CASE("tagged recursive custom constructors receive payloads without discriminators")
{
    const auto binding =
        tagged<std::unique_ptr<TaggedTreeBase>>("kind").add_case("node", tagged_tree_binding());
    TaggedTreeNode root;
    root.value = 1;
    TaggedTreeNode child;
    child.value = 2;
    root.children.push_back(std::move(child));

    const auto saved = binding.to_config(std::make_unique<TaggedTreeNode>(root));
    REQUIRE(saved.get<std::string>("kind") == "node");
    REQUIRE(ValueView(saved.get<ArrayValue>("children").front().get<TableValue>().at("kind"))
                .as<std::string>() == "node");

    const auto restored = binding.from_config(saved);
    const auto* node = dynamic_cast<const TaggedTreeNode*>(restored.get());
    REQUIRE(node != nullptr);
    REQUIRE(node->children.size() == 1);
    CHECK(node->value == 1);
    CHECK(node->children.front().value == 2);
}

TEST_CASE("recursive binding properties and nested containers compose existing converters")
{
    struct Group
    {
        int value = 0;
        std::vector<std::vector<Group>> groups;
    };
    const auto binding =
        bind<Group>()
            .field(Field::Int("value"), &Group::value)
            .field(Field::Array("groups", Schema::self).array().default_empty(),
                   tiny_schema::property([](const Group& group) -> const auto&
                                         { return group.groups; },
                                         [](Group& group, std::vector<std::vector<Group>> groups)
                                         { group.groups = std::move(groups); }));
    const auto saved = binding.to_config(Group{1, {{{2, {}}, {3, {}}}}});
    const auto restored = binding.from_config(saved);
    REQUIRE(restored.groups.size() == 1);
    REQUIRE(restored.groups.front().size() == 2);
    CHECK(restored.groups.front()[1].value == 3);

    struct NamedNode
    {
        int value = 0;
        std::map<std::string, NamedNode> children;
    };
    const auto schema = Schema::Definitions(
        "node", {{"node", Schema{Field::Int("value"), Field::Map("children", Schema::ref("node"))
                                                          .default_value(make_table_value({}))}}});
    const auto mapping = bind<NamedNode>(schema)
                             .field("children", &NamedNode::children)
                             .field("value", &NamedNode::value);
    auto mapped_copy = mapping;
    const auto config = mapped_copy.to_config(NamedNode{1, {{"first", {2, {}}}}});
    CHECK(config.get<int>("value") == 1);
    CHECK(mapped_copy.from_config(config).children.at("first").value == 2);
}

TEST_CASE("mutually recursive bindings reuse a named definitions collection")
{
    const auto& binding = branch_binding();
    const Value raw = make_table_value(
        {{"label", "root"},
         {"leaves", ArrayValue{make_table_value(
                        {{"weight", 2},
                         {"branches", ArrayValue{make_table_value({{"label", "child"}})}}})}}});
    const auto root = binding.read(ValueView(raw, "forest"));
    REQUIRE(root.leaves.size() == 1);
    REQUIRE(root.leaves.front().branches.size() == 1);
    CHECK(root.leaves.front().branches.front().label == "child");
    CHECK(root.leaves.front().branches.front().leaves.empty());
    const auto saved = binding.to_config(root);
    CHECK(saved.get<std::string>("label") == "root");
    CHECK(binding.from_config(saved).leaves.front().weight == 2);
    CHECK(leaf_binding()
              .from_config(leaf_binding().to_config(root.leaves.front()))
              .branches.front()
              .label == "child");
    CHECK_NOTHROW(Config(export_schema(binding.schema()), exported_schema_schema()));
    CHECK_THROWS_AS(forest_schema().definition("missing"), Error);

    auto invalid = raw;
    invalid.get<TableValue>().at("leaves").get<ArrayValue>().front().get<TableValue>().at(
        "weight") = to_value(-1);
    CHECK_THROWS_WITH_AS(binding.read(ValueView(invalid, "forest")),
                         doctest::Contains("forest.leaves[0].weight"), Error);
    auto invalid_record = root;
    invalid_record.leaves.front().weight = -1;
    CHECK_THROWS_AS(binding.to_config(invalid_record), Error);
}

TEST_CASE("binding an existing schema keeps validation and maps names independently of order")
{
    struct Pair
    {
        int first = 0;
        int second = 0;
    };
    Schema schema{Field::Int("first"), Field::Int("second").min(0),
                  Field::String("label").default_value("default")};
    int checks = 0;
    schema.add_validator([&](const Config&) { ++checks; });
    auto mapping = bind<Pair>(schema)
                       .field(std::string_view{"second"}, &Pair::second)
                       .field(std::string{"first"}, &Pair::first);
    CHECK(checks == 0);
    const auto config = mapping.to_config(Pair{1, 2});
    CHECK(checks == 1);
    CHECK(config.get<int>("first") == 1);
    CHECK(config.get<int>("second") == 2);
    CHECK(config.get<std::string>("label") == "default");
    CHECK(mapping.from_config(config).second == 2);
    CHECK_THROWS_AS(mapping.field("first", &Pair::first), Error);
    CHECK_THROWS_AS(mapping.field("unknown", &Pair::first), Error);
    CHECK_THROWS_AS(mapping.field(Field::Int("first"), &Pair::first), Error);
    CHECK(mapping.to_config(Pair{3, 4}).get<int>("second") == 4);
    CHECK_THROWS_AS(mapping.to_config(Pair{1, -1}), Error);

    CHECK_THROWS_AS(bind<Pair>(Schema{Field::Table("next", Schema::self)}), Error);
    CHECK_THROWS_AS(bind<Pair>(Schema{Field::Array("next", Schema::ref("missing"))}), Error);
    CHECK_THROWS_AS(bind<Pair>(Schema::Tagged("kind", {{"pair", schema}})), Error);
}

TEST_CASE("deferred converters resolve only during conversion and compose through containers")
{
    int calls = 0;
    const auto mapping = tree_binding();
    const auto deferred = defer_converter<TreeNode>(
        [&]() -> const auto&
        {
            ++calls;
            return mapping;
        });
    const auto copy = deferred;
    CHECK(calls == 0);
    const auto value = to_value(std::vector<TreeNode>{{1, {}}}, copy);
    CHECK(calls == 1);
    const auto restored = ValueView(value).as<std::vector<TreeNode>>(copy);
    CHECK(calls == 2);
    REQUIRE(restored.size() == 1);
    CHECK(restored.front().value == 1);
}

TEST_CASE("Automatic self recursion validates each node once in both directions")
{
    auto binding = tree_binding();
    int calls = 0;
    binding.add_validator([&](const Config&) { ++calls; });
    TreeNode root{0, {}};
    auto* leaf = &root;
    for (int i = 1; i < 10; ++i)
    {
        leaf->children.push_back(TreeNode{i, {}});
        leaf = &leaf->children.back();
    }
    const auto saved = binding.to_config(root);
    CHECK(calls == 10);
    calls = 0;
    const auto restored = binding.from_config(saved);
    CHECK(calls == 10);
    CHECK(restored.children.front().value == 1);
    calls = 0;
    auto copy = binding;
    auto moved = std::move(copy);
    const auto raw = to_value(saved);
    CHECK(moved.read(ValueView(raw)).children.front().value == 1);
    CHECK(calls == 10);
    auto invalid = raw;
    invalid.get<TableValue>().at("children").get<ArrayValue>()[0].get<TableValue>().at("value") =
        to_value(-1);
    CHECK_THROWS_WITH_AS(moved.read(ValueView(invalid, "tree")),
                         doctest::Contains("tree.children[0].value"), Error);
}

TEST_CASE("Automatic recursive property conversion composes vectors and fixed arrays")
{
    struct Node
    {
        int value = 0;
        std::vector<std::array<Node, 2>> children;
    };
    int calls = 0;
    const auto binding =
        bind<Node>()
            .field(Field::Int("value"), &Node::value)
            .field(Field::Table("children", Schema::self).array(2).array().default_empty(),
                   tiny_schema::property([](const Node& n) -> const auto& { return n.children; },
                                         [](Node& n, std::vector<std::array<Node, 2>> children)
                                         { n.children = std::move(children); }))
            .add_validator([&](const Config&) { ++calls; });
    Node root;
    root.children.resize(1);
    root.children[0][1].value = 2;
    const auto saved = binding.to_config(root);
    CHECK(calls == 3);
    calls = 0;
    CHECK(binding.from_config(saved).children[0][1].value == 2);
    CHECK(calls == 3);
}

TEST_CASE("Recursive conversion still enforces a binding different from the child declaration")
{
    const Schema weaker{Field::Int("value"),
                        Field::Array("children", Schema::self).default_empty()};
    const auto binding =
        bind<TreeNode>()
            .field(Field::Int("value").min(0), &TreeNode::value)
            .field(Field::Array("children", weaker).default_empty(), &TreeNode::children);
    const Value raw = make_table_value(
        {{"value", 1}, {"children", ArrayValue{make_table_value({{"value", -1}})}}});
    CHECK_NOTHROW(Config(raw.get<TableValue>(), binding.schema()));
    try
    {
        binding.read(ValueView(raw, "tree"));
        FAIL("The recursive binding must reject the weaker child's negative value");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error).find("tree.children[0].value") != std::string::npos);
    }
    CHECK_THROWS_AS(binding.to_config(TreeNode{1, {{-1, {}}}}), Error);
}

TEST_CASE("Tagged bindings round trip recursive payloads without duplicate validation")
{
    struct Base
    {
        virtual ~Base() = default;
        virtual std::string_view kind() const = 0;
    };
    struct Node : Base
    {
        int value = 0;
        std::vector<Node> children;
        std::string_view kind() const override
        {
            return "node";
        }
    };
    int calls = 0;
    const auto payload =
        bind<Node>()
            .field(Field::Int("value").min(0), &Node::value)
            .field(Field::Array("children", Schema::self).default_empty(), &Node::children)
            .add_validator([&](const Config&) { ++calls; });
    auto binding = tagged<std::unique_ptr<Base>>("kind").add_case("node", payload);
    Node root;
    root.children.emplace_back();
    root.children.front().value = 1;
    root.children.front().children.emplace_back();
    const auto saved = binding.to_config(std::make_unique<Node>(root));
    CHECK(calls == 3);
    CHECK(saved.get<std::vector<Config>>("children").front().get<std::string>("kind") == "node");
    calls = 0;
    const auto restored = binding.from_config(saved);
    REQUIRE(dynamic_cast<Node*>(restored.get()));
    REQUIRE(static_cast<Node&>(*restored).children.size() == 1);
    CHECK(static_cast<Node&>(*restored).children.front().value == 1);
    CHECK(static_cast<Node&>(*restored).children.front().children.size() == 1);
    CHECK(calls == 3);
    auto copy = binding;
    auto moved = std::move(copy);
    const auto raw = to_value(saved);
    CHECK_NOTHROW(moved.read(ValueView(raw, "tree")));
    auto invalid = raw;
    invalid.get<TableValue>().at("children").get<ArrayValue>()[0].get<TableValue>().at("kind") =
        to_value("wrong");
    CHECK_THROWS_WITH_AS(binding.read(ValueView(invalid)), doctest::Contains("children[0].kind"),
                         Error);
    CHECK_FALSE(payload.to_config(root).contains("kind"));
    CHECK_FALSE(
        payload.to_config(root).get<std::vector<Config>>("children").front().contains("kind"));
}
