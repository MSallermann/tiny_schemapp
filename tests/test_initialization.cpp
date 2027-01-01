#include <doctest/doctest.h>

#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

TEST_CASE("Construction hooks own copy-only callbacks and preserve their invocation policy")
{
    // An explicitly deleted move must not invalidate the advertised copyable callback contract.
    struct Record
    {
        int value = 0;
    };
    struct Factory
    {
        int next = 40;
        Factory() = default;
        Factory(const Factory&) = default;
        Factory(Factory&&) = delete;
        Record operator()(const Config&)
        {
            return {++next};
        }
    };
    struct ContextFactory
    {
        int next = 0;
        ContextFactory() = default;
        ContextFactory(const ContextFactory&) = default;
        ContextFactory(ContextFactory&&) = delete;
        Record operator()(const Config&, const ReadContext& context)
        {
            return {*context.get_if<int>() + ++next};
        }
    };
    const auto check = []<typename Callback>()
    {
        Callback callback;
        const int offset = 40;
        const ReadContext context(offset);
        const Config absent({}, Schema{});
        const Config supplied(make_table({{"value", 9}}), Schema{Field::Int("value")});
        auto initialized = bind<Record>().field(Field::Int("value").optional(), &Record::value);
        auto constructed = initialized;
        initialized.initialize(callback);
        constructed.construct(Callback{});
        const auto copy = initialized;
        CHECK(initialized.from_config(absent, context).value == 41);
        CHECK(initialized.from_config(absent, context).value == 42);
        CHECK(copy.from_config(absent, context).value == 41);
        CHECK(initialized.from_config(supplied, context).value == 9);
        CHECK(constructed.from_config(supplied, context).value == 41);
        // Cover both argument forms for each hook, including callback replacement.
        initialized.initialize(Callback{});
        constructed.construct(callback);
        CHECK(initialized.from_config(absent, context).value == 41);
        CHECK(constructed.from_config(absent, context).value == 41);
    };
    check.template operator()<Factory>();
    check.template operator()<ContextFactory>();
}

TEST_CASE("initializers create move-only records before all mapped assignments")
{
    struct Settings
    {
        explicit Settings(int seed)
            : resource(std::make_unique<int>(seed)),
              values(1, seed),
              optional(seed),
              defaulted(seed)
        {
        }
        std::unique_ptr<int> resource;
        std::vector<int> values;
        int optional;
        int defaulted;
        int derived = 0;
        int property_value = 0;
    };
    static_assert(!std::default_initializable<Settings>);
    static_assert(!std::copy_constructible<Settings>);
    std::vector<std::string> events;
    const auto binding =
        bind<Settings>()
            .field(Field::Int("seed").default_value(4))
            .field(Field::Int("optional").optional(), &Settings::optional)
            .field(Field::Int("defaulted").default_value(7), &Settings::defaulted)
            .field(Field::Int("first").default_value(8), element(&Settings::values, 0))
            .field(Field::Int("derived").optional(), member(&Settings::derived)
                                                         .load_from(
                                                             [&](TableView input)
                                                             {
                                                                 events.push_back("reader");
                                                                 return input["seed"].as<int>() * 3;
                                                             }))
            .field(Field::Int("property").default_value(5),
                   property([](const Settings& value) { return value.property_value; },
                            [&](Settings& value, int n)
                            {
                                events.push_back("setter");
                                CHECK(*value.resource == 4);
                                CHECK(value.values.at(0) == 8);
                                CHECK(value.derived == 12);
                                value.property_value = n;
                            }))
            .initialize(
                [&](const Config& config)
                {
                    events.push_back("initialize");
                    CHECK(config.get<int>("defaulted") == 7);
                    return Settings{config.get<int>("seed")};
                })
            .add_validator([&](const Config&) { events.push_back("validate"); });

    const Config input({}, Schema{});
    const auto value = binding.from_config(input);
    CHECK(events == std::vector<std::string>{"validate", "initialize", "reader", "setter"});
    CHECK(value.optional == 4);
    CHECK(value.defaulted == 7);
    CHECK(value.property_value == 5);
    CHECK_FALSE(input.contains("seed"));

    events.clear();
    const auto saved = binding.to_config(value);
    CHECK(events == std::vector<std::string>{"validate"});
    CHECK(saved.get<int>("derived") == 12);
    CHECK(saved.get<int>("optional") == 4);
    CHECK(saved.get<int>("first") == 8);

    events.clear();
    const Config schema_only({}, binding.schema());
    CHECK(events == std::vector<std::string>{"validate"});
    events.clear();
    const Value invalid = make_table_value({{"defaulted", "wrong type"}});
    CHECK_THROWS_AS(binding.read(ValueView(invalid)), Error);
    CHECK(events.empty());

    auto rejecting = binding;
    rejecting.add_validator([](const Config&) { throw Error("rejected by validator"); });
    CHECK_THROWS_AS(rejecting.from_config(input), Error);
    CHECK(events == std::vector<std::string>{"validate"});
}

TEST_CASE("initializers are owned, copied, replaceable, and independent of field registration")
{
    struct Settings
    {
        int n;
    };
    const auto factory = []
    {
        return bind<Settings>()
            .initialize([next = 0](const Config&) mutable { return Settings{++next}; })
            .field(Field::Int("n").optional(), &Settings::n);
    };
    auto binding = factory();
    const auto copy = binding;
    const Config input({}, Schema{});
    CHECK(binding.from_config(input).n == 1);
    CHECK(binding.from_config(input).n == 2);
    CHECK(copy.from_config(input).n == 1);

    CHECK_THROWS_WITH_AS(binding.initialize({}), "A binding initializer cannot be empty", Error);
    CHECK(binding.from_config(input).n == 3);
    binding.initialize([](const Config&) { return Settings{99}; });
    const auto moved = std::move(binding);
    CHECK(moved.from_config(input).n == 99);
    CHECK(copy.from_config(input).n == 2);
    // Supplied values still overwrite initialized values.
    const Value supplied = make_table_value({{"n", 42}});
    CHECK(moved.read(ValueView(supplied)).n == 42);
}

TEST_CASE("initialize and construct reject conflicts without changing the registered factory")
{
    struct Settings
    {
        explicit Settings(int value) : n(value) {}
        int n;
    };
    int readers = 0;
    const auto fields = bind<Settings>().field(Field::Int("n").optional(), member(&Settings::n)
                                                                               .load_from(
                                                                                   [&](TableView)
                                                                                   {
                                                                                       ++readers;
                                                                                       return 7;
                                                                                   }));
    auto initialized = fields;
    initialized.initialize([](const Config&) { return Settings{1}; });
    CHECK_THROWS_WITH_AS(initialized.construct([](const Config&) { return Settings{2}; }),
                         doctest::Contains("cannot combine initialize() and construct()"), Error);
    const Config input({}, Schema{});
    CHECK(initialized.from_config(input).n == 7);
    CHECK(readers == 1);

    auto constructed = fields;
    constructed.construct([](const Config&) { return Settings{9}; });
    CHECK_THROWS_WITH_AS(constructed.initialize([](const Config&) { return Settings{1}; }),
                         doctest::Contains("cannot combine initialize() and construct()"), Error);
    CHECK(constructed.from_config(input).n == 9);
    CHECK(readers == 1);
    constructed.construct([](const Config&) { return Settings{10}; });
    CHECK(constructed.from_config(input).n == 10);
}

TEST_CASE("initialization still requires writable mappings")
{
    struct Settings
    {
        explicit Settings(int n) : n(n) {}
        const int n;
    };
    int initializations = 0;
    auto binding = bind<Settings>();
    SUBCASE("const member")
    {
        binding.field(Field::Int("n"), &Settings::n);
    }
    SUBCASE("getter-only property")
    {
        binding.field(Field::Int("n"), property([](const Settings& value) { return value.n; }));
    }
    auto initialized = binding;
    initialized.initialize(
        [&](const Config& config)
        {
            ++initializations;
            return Settings{config.get<int>("n")};
        });
    const Config input(make_table({{"n", 3}}), Schema{Field::Int("n")});
    CHECK_THROWS_WITH_AS(initialized.from_config(input),
                         doctest::Contains("cannot be assigned automatically"), Error);
    CHECK(initializations == 0);
    binding.construct([](const Config& config) { return Settings{config.get<int>("n")}; });
    CHECK(binding.from_config(input).n == 3);
}

TEST_CASE("construct still supports records that cannot be copied or moved")
{
    struct Immovable
    {
        explicit Immovable(int n) : n(n) {}
        Immovable(const Immovable&) = delete;
        const int n;
    };
    const auto binding =
        bind<Immovable>()
            .field(Field::Int("n"), &Immovable::n)
            .construct([](const Config& config) { return Immovable{config.get<int>("n")}; });
    const Config input(make_table({{"n", 3}}), binding.schema());
    const auto value = binding.from_config(input);
    CHECK(value.n == 3);
}

TEST_CASE("initializer exceptions stop assignment and retain nested record paths")
{
    struct Child
    {
        explicit Child(int n) : n(n) {}
        int n;
    };
    int readers = 0;
    const auto child = bind<Child>()
                           .field(Field::Int("n").optional(), member(&Child::n).load_from(
                                                                  [&](TableView)
                                                                  {
                                                                      ++readers;
                                                                      return 1;
                                                                  }))
                           .initialize([](const Config&) -> Child
                                       { throw std::runtime_error("initializer failed"); });
    const Config empty({}, Schema{});
    CHECK_THROWS_WITH_AS(child.from_config(empty), "initializer failed", std::runtime_error);
    CHECK(readers == 0);
    struct Parent
    {
        std::vector<Child> items;
    };
    const auto parent = bind<Parent>().field(Field::Array("items", child.schema()),
                                             member(&Parent::items).convert_with(child));
    const Value input = make_table_value({{"items", ArrayValue{Value{TableValue{}}}}});
    try
    {
        parent.read(ValueView(input, "outer"));
        FAIL("expected initialization failure");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error).find("outer.items[0]") != std::string::npos);
        CHECK(format_error(error).find("initializer failed") != std::string::npos);
    }
    CHECK(readers == 0);
}

TEST_CASE("recursive initialization uses each node's normalized config without revalidation")
{
    struct Node
    {
        explicit Node(int seed) : seed(seed) {}
        const int seed;
        int n = 0;
        std::vector<Node> children;
    };
    int validations = 0;
    std::vector<int> seeds;
    auto binding =
        bind<Node>()
            .field(Field::Int("n").default_value(3), &Node::n)
            .field(Field::Array("children", Schema::self).default_empty(), &Node::children)
            .initialize(
                [&](const Config& config)
                {
                    const int n = config.get<int>("n");
                    seeds.push_back(n);
                    CHECK(config.contains("children"));
                    return Node{n * 10};
                })
            .add_validator([&](const Config&) { ++validations; });
    auto copy = binding;
    const auto moved = std::move(copy);
    binding.initialize([](const Config&) -> Node { throw Error("original factory replaced"); });
    const Value input = make_table_value(
        {{"n", 1}, {"children", ArrayValue{make_table_value({{"n", 2}}), Value{TableValue{}}}}});
    const auto value = moved.read(ValueView(input));
    CHECK(validations == 3);
    CHECK(seeds == std::vector<int>{1, 2, 3});
    CHECK(value.seed == 10);
    REQUIRE(value.children.size() == 2);
    CHECK(value.children[0].seed == 20);
    CHECK(value.children[0].n == 2);
    CHECK(value.children[1].seed == 30);
    CHECK(value.children[1].n == 3);
    validations = 0;
    const auto saved = moved.to_config(value);
    CHECK(validations == 3);
    CHECK(seeds.size() == 3);
    validations = 0;
    CHECK(moved.from_config(saved).children[1].seed == 30);
    CHECK(validations == 3);
}

TEST_CASE("tagged initialization sees payloads without discriminators at every node")
{
    struct Base
    {
        virtual ~Base() = default;
        virtual std::string_view kind() const = 0;
    };
    struct Node : Base
    {
        explicit Node(int seed) : seed(seed) {}
        std::string_view kind() const override
        {
            return "node";
        }
        int seed;
        int n = 0;
        std::vector<Node> children;
    };
    int validations = 0;
    int initializations = 0;
    const auto node =
        bind<Node>()
            .field(Field::Int("n").default_value(2), &Node::n)
            .field(Field::Array("children", Schema::self).default_empty(), &Node::children)
            .initialize(
                [&](const Config& config)
                {
                    ++initializations;
                    CHECK_FALSE(config.contains("kind"));
                    return Node{config.get<int>("n") * 10};
                })
            .add_validator([&](const Config&) { ++validations; });
    const auto binding = tagged<std::unique_ptr<Base>>("kind").add_case("node", node);
    const Value input =
        make_table_value({{"kind", "node"},
                          {"n", 1},
                          {"children", ArrayValue{make_table_value({{"kind", "node"}})}}});
    const auto value = binding.read(ValueView(input));
    const auto& root = dynamic_cast<const Node&>(*value);
    CHECK(root.seed == 10);
    CHECK(root.n == 1);
    REQUIRE(root.children.size() == 1);
    CHECK(root.children[0].seed == 20);
    CHECK(root.children[0].n == 2);
    CHECK(initializations == 2);
    CHECK(validations == 2);
    validations = 0;
    CHECK(binding.to_config(value).get<std::string>("kind") == "node");
    CHECK(validations == 2);
    CHECK(initializations == 2);
}
