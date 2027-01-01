#include <doctest/doctest.h>

#include <tiny_schema++/schema.hpp>

using namespace tiny_schema;

namespace
{
struct Number
{
    int value = 0;
};

struct Text
{
    std::string text;
};

auto number_binding()
{
    return bind<Number>().field(Field::Int("value").min(0).default_value(7), &Number::value);
}

auto text_binding()
{
    return bind<Text>().field(Field::String("text"), &Text::text);
}

struct MoveOnly
{
    std::unique_ptr<int> value;
};

auto move_only_binding()
{
    return bind<MoveOnly>()
        .field(Field::Int("value").min(0),
               property([](const MoveOnly& value) { return *value.value; }))
        .construct([](const Config& config)
                   { return MoveOnly{std::make_unique<int>(config.get<int>("value"))}; });
}

// An application-owned, move-only erased value. Payloads share no base class.
class AnyRecord
{
    struct Concept
    {
        virtual ~Concept() = default;
    };

    template <typename T>
    struct Model : Concept
    {
        explicit Model(T value) : value(std::move(value)) {}
        T value;
    };

    std::unique_ptr<Concept> object_;

   public:
    template <typename T>
        requires(!std::same_as<T, AnyRecord>)
    explicit AnyRecord(T value) : object_(std::make_unique<Model<T>>(std::move(value)))
    {
    }

    template <typename T>
    const T* target() const
    {
        const auto* model = dynamic_cast<const Model<T>*>(object_.get());
        return model ? &model->value : nullptr;
    }
};

struct RecordStorage
{
    std::shared_ptr<int> constructions;
    explicit RecordStorage(std::shared_ptr<int> count) : constructions(std::move(count)) {}

    template <typename T>
    AnyRecord wrap(T value) const
    {
        ++*constructions;
        return AnyRecord{std::move(value)};
    }

    template <typename T>
    const T* get_if(const AnyRecord& value) const
    {
        return value.target<T>();
    }
};
}  // namespace

TEST_CASE("Record and tagged bindings support explicitly deleted move constructors")
{
    // A deleted move wins overload resolution over a copy, unlike an absent move constructor.
    // Exercise record construction and each supplied storage adapter with that stricter case.
    struct Base
    {
        virtual ~Base() = default;
    };
    struct CopyOnly : Base
    {
        int value = 0;
        CopyOnly() = default;
        CopyOnly(const CopyOnly&) = default;
        CopyOnly(CopyOnly&&) = delete;
    };
    const auto binding = bind<CopyOnly>().field(Field::Int("value"), &CopyOnly::value);
    const Config input(make_table({{"value", 42}}), binding.schema());
    CHECK(binding.from_config(input).value == 42);
    auto initialized = binding;
    initialized.initialize([](const Config&) { return CopyOnly{}; });
    CHECK(initialized.from_config(input).value == 42);

    const auto erased = tagged<std::any>("kind").add_case("copy", binding);
    const Config tagged_input(make_table({{"kind", "copy"}, {"value", 42}}), erased.schema());
    const auto any = erased.from_config(tagged_input);
    CHECK(std::any_cast<const CopyOnly&>(any).value == 42);
    CHECK(erased.to_config(any).get<int>("value") == 42);
    const auto variant_binding = tagged<std::variant<CopyOnly>>("kind").add_case("copy", binding);
    const auto variant = variant_binding.from_config(tagged_input);
    CHECK(std::get<CopyOnly>(variant).value == 42);
    const auto pointer_binding = tagged<std::unique_ptr<Base>>("kind").add_case("copy", binding);
    const auto pointer = pointer_binding.from_config(tagged_input);
    CHECK(dynamic_cast<const CopyOnly&>(*pointer).value == 42);
}

TEST_CASE("The tagged factory accepts copy-only storage adapters from lvalues and prvalues")
{
    // The factory adds a by-value hop; it must honor the same contract as direct construction.
    struct CopyOnlyStorage : tagged_storage<std::any>
    {
        CopyOnlyStorage() = default;
        CopyOnlyStorage(const CopyOnlyStorage&) = default;
        CopyOnlyStorage(CopyOnlyStorage&&) = delete;
    };
    const CopyOnlyStorage storage;
    for (const auto& binding :
         {tagged<std::any>("kind", storage).add_case("number", number_binding()),
          tagged<std::any>("kind", CopyOnlyStorage{}).add_case("number", number_binding())})
    {
        const Config input(make_table({{"kind", "number"}, {"value", 42}}), binding.schema());
        const auto value = binding.from_config(input);
        CHECK(std::any_cast<const Number&>(value).value == 42);
        CHECK(binding.to_config(value).get<int>("value") == 42);
    }
}

TEST_CASE("Tagged payloads retain null optional arrays and self tables")
{
    struct Payload
    {
        std::optional<std::vector<int>> items;
    };
    const auto payload = bind<Payload>()
                             .field(Field::Int("items").array().optional(), &Payload::items)
                             .field(Field::Table("next", Schema::self).optional());
    const auto binding = tagged<std::variant<Payload>>("kind").add_case("payload", payload);
    const auto saved = binding.to_config(std::variant<Payload>{Payload{}});
    CHECK(saved.at("items").holds<Null>());
    CHECK_FALSE(std::get<Payload>(binding.from_config(saved)).items.has_value());

    const auto with_null_child = saved.with_values({{"next", Value{Null{}}}}, binding.schema());
    CHECK_FALSE(std::get<Payload>(binding.from_config(with_null_child)).items.has_value());

    const auto populated = binding.to_config(std::variant<Payload>{Payload{{{1, 2}}}});
    CHECK(std::get<Payload>(binding.from_config(populated)).items == std::vector<int>{1, 2});
}

TEST_CASE("tagged any stores unrelated records and validates once in both directions")
{
    int payload_checks = 0;
    int tagged_checks = 0;
    auto number = number_binding().add_validator([&](const Config&) { ++payload_checks; });
    auto binding = tagged<std::any>("kind")
                       .add_case("number", number)
                       .add_case("text", text_binding())
                       .add_validator(
                           [&](const Config& input)
                           {
                               CHECK(input.contains("kind"));
                               CHECK(payload_checks == ++tagged_checks);
                           });
    static_assert(ValueConverterFor<decltype(binding), std::any>);
    const Value raw = make_table_value({{"kind", "number"}});
    const auto value = binding.read(ValueView(raw));
    CHECK(std::any_cast<const Number&>(value).value == 7);
    CHECK(payload_checks == 1);
    CHECK(tagged_checks == 1);
    const auto saved = binding.to_config(value);
    CHECK(saved.get<std::string>("kind") == "number");
    CHECK(saved.get<int>("value") == 7);
    CHECK(payload_checks == 2);
    CHECK(tagged_checks == 2);
    CHECK_FALSE(ValueView(raw).as_table().contains("value"));
    const Value unknown = make_table_value({{"kind", "missing"}});
    CHECK_THROWS_AS(binding.read(ValueView(unknown)), Error);
    CHECK_THROWS_AS(binding.to_config(std::any{Number{-1}}), Error);
    CHECK_THROWS_AS(binding.write(std::any{}), Error);
    CHECK_THROWS_AS(binding.write(std::any{42}), Error);
    CHECK_THROWS_AS(binding.add_case("number", text_binding()), Error);
    CHECK(binding.schema().tagged->alternatives.size() == 2);
    auto empty = tagged<std::any>("kind");
    CHECK_THROWS_AS(empty.schema(), Error);
    CHECK_THROWS_AS(empty.write(std::any{Number{}}), Error);
}

TEST_CASE("tagged any composes through containers without wrapping the whole container")
{
    const auto item = tagged<std::any>("kind")
                          .add_case("number", number_binding())
                          .add_case("text", text_binding());
    struct Collection
    {
        std::vector<std::any> items;
    };
    const auto binding = bind<Collection>().field(Field::Table("items", item.schema()).array(),
                                                  member(&Collection::items).convert_with(item));
    const Collection original{{Number{12}, Text{"hello"}}};
    const auto saved = binding.to_config(original);
    const auto entries = saved.get<std::vector<Config>>("items");
    REQUIRE(entries.size() == 2);
    CHECK(entries[0].get<std::string>("kind") == "number");
    CHECK(entries[0].get<int>("value") == 12);
    CHECK(entries[1].get<std::string>("kind") == "text");
    CHECK(entries[1].get<std::string>("text") == "hello");
    const auto restored = binding.from_config(saved);
    REQUIRE(restored.items.size() == 2);
    CHECK(std::any_cast<const Number&>(restored.items[0]).value == 12);
    CHECK(std::any_cast<const Text&>(restored.items[1]).text == "hello");
    CHECK(binding.from_config(binding.to_config(Collection{})).items.empty());
}

TEST_CASE("tagged variant supports move-only alternatives and container composition")
{
    using Item = std::variant<MoveOnly, Text, std::monostate>;
    const auto binding = tagged<Item>("kind")
                             .add_case("number", move_only_binding())
                             .add_case("text", text_binding());
    static_assert(ValueConverterFor<decltype(binding), Item>);
    struct Collection
    {
        std::map<std::string, std::vector<Item>> groups;
    };
    const auto collection =
        bind<Collection>().field(Field::Map("groups", Type::array(Type::table(binding.schema()))),
                                 member(&Collection::groups).convert_with(binding));
    Collection original;
    original.groups["a"].emplace_back(MoveOnly{std::make_unique<int>(12)});
    original.groups["a"].emplace_back(Text{"hello"});
    original.groups["empty"];
    const auto saved = collection.to_config(original);
    const auto loaded = collection.from_config(saved);
    CHECK(*std::get<MoveOnly>(loaded.groups.at("a")[0]).value == 12);
    CHECK(std::get<Text>(loaded.groups.at("a")[1]).text == "hello");
    CHECK(loaded.groups.at("empty").empty());
    CHECK_THROWS_AS(binding.to_config(Item{std::monostate{}}), Error);
}

TEST_CASE("tagged custom storage is owned and works with non-default move-only erased values")
{
    auto constructions = std::make_shared<int>(0);
    auto original = tagged<AnyRecord>("type", RecordStorage{constructions})
                        .add_case("number", move_only_binding())
                        .add_case("text", text_binding());
    static_assert(ValueConverterFor<decltype(original), AnyRecord>);
    static_assert(!std::is_default_constructible_v<AnyRecord>);
    static_assert(!std::is_copy_constructible_v<AnyRecord>);
    auto copy = original;
    auto binding = std::move(copy);
    const Value raw = make_table_value({{"type", "number"}, {"value", 8}});
    const auto loaded = binding.read(ValueView(raw));
    REQUIRE(loaded.target<MoveOnly>());
    CHECK(*loaded.target<MoveOnly>()->value == 8);
    CHECK(*constructions == 1);
    const auto saved = binding.to_config(loaded);
    CHECK(saved.get<std::string>("type") == "number");
    CHECK(saved.get<int>("value") == 8);
    CHECK(*constructions == 1);
    const auto restored = original.from_config(saved);
    CHECK(*restored.target<MoveOnly>()->value == 8);
    CHECK(*constructions == 2);
    CHECK_THROWS_AS(binding.to_config(AnyRecord{Number{}}), Error);
}

TEST_CASE("tagged writes reject ambiguous storage before running getters or validators")
{
    int writes = 0;
    const auto number =
        bind<Number>()
            .field(Field::Int("value"), property(
                                            [&](const Number& value)
                                            {
                                                ++writes;
                                                return value.value;
                                            }))
            .construct([](const Config& input) { return Number{input.get<int>("value")}; });
    auto binding = tagged<std::any>("kind").add_case("first", number).add_case("second", number);
    CHECK_THROWS_WITH_AS(binding.to_config(std::any{Number{}}),
                         doctest::Contains("Ambiguous tagged value"), Error);
    CHECK(writes == 0);

    struct Base
    {
        virtual ~Base() = default;
    };
    struct Derived : Base
    {
    };
    auto pointers = tagged<std::unique_ptr<Base>>("kind")
                        .add_case("base", bind<Base>())
                        .add_case("derived", bind<Derived>());
    CHECK_THROWS_WITH_AS(pointers.to_config(std::make_unique<Derived>()),
                         doctest::Contains("Ambiguous tagged value"), Error);
    CHECK(pointers.to_config(std::make_unique<Base>()).get<std::string>("kind") == "base");
    CHECK_THROWS_AS(pointers.write(std::unique_ptr<Base>{}), Error);
}

TEST_CASE("tagged pointers do not require or consult a kind method")
{
    struct Base
    {
        virtual ~Base() = default;
    };
    struct Item : Base
    {
        int value = 0;
        std::string kind() const
        {
            return "not-the-config-tag";
        }
    };
    auto binding = tagged<std::unique_ptr<Base>>("kind").add_case(
        "item", bind<Item>().field(Field::Int("value").default_value(3), &Item::value));
    const Value raw = make_table_value({{"kind", "item"}});
    const auto loaded = binding.read(ValueView(raw));
    REQUIRE(dynamic_cast<const Item*>(loaded.get()));
    CHECK(binding.to_config(loaded).get<std::string>("kind") == "item");
}

TEST_CASE("tagged any preserves recursive normalization and removes payload discriminators")
{
    struct Node
    {
        int value = 0;
        std::vector<Node> children;
    };
    int checks = 0;
    int initializations = 0;
    auto node = bind<Node>()
                    .field(Field::Int("value").default_value(1), &Node::value)
                    .field(Field::Array("children", Schema::self).default_empty(), &Node::children)
                    .add_validator([&](const Config&) { ++checks; })
                    .initialize(
                        [&](const Config& config)
                        {
                            ++initializations;
                            CHECK_FALSE(config.contains("kind"));
                            return Node{};
                        });
    auto binding = tagged<std::any>("kind").add_case("node", node);
    const Value raw =
        make_table_value({{"kind", "node"}, {"children", ArrayValue{make_table_value({})}}});
    const auto value = binding.read(ValueView(raw));
    REQUIRE(std::any_cast<const Node&>(value).children.size() == 1);
    CHECK(std::any_cast<const Node&>(value).children.front().value == 1);
    CHECK(checks == 2);
    CHECK(initializations == 2);
    const auto saved = binding.to_config(value);
    CHECK(checks == 4);
    CHECK(initializations == 2);
    CHECK(saved.get<std::vector<Config>>("children").front().get<std::string>("kind") == "node");
}
