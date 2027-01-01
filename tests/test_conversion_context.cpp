#include <doctest/doctest.h>
#include <tiny_schema++/tiny_schema.hpp>
#include <filesystem>

using namespace tiny_schema;

namespace
{
struct Options
{
    int offset = 0;
};

// Borrowed options must outlive the context. Test const rvalues explicitly: deduction through
// Options& can accept them even though non-const temporaries are already rejected.
template <typename Context, typename Option>
concept CanOverrideContext = requires(const Context& context, Option&& option) {
    context.with(std::forward<Option>(option));
};

static_assert(std::is_constructible_v<ReadContext, const Options&>);
static_assert(std::is_constructible_v<WriteContext, Options&>);
static_assert(!std::is_constructible_v<ReadContext, Options&&>);
static_assert(!std::is_constructible_v<ReadContext, const Options&&>);
static_assert(!std::is_constructible_v<WriteContext, const Options&&>);
static_assert(CanOverrideContext<ReadContext, const Options&>);
static_assert(!CanOverrideContext<ReadContext, const Options>);
static_assert(!CanOverrideContext<WriteContext, const Options>);
struct Service
{
    std::unique_ptr<int> token = std::make_unique<int>(42);
};

int offset(const auto& context)
{
    const auto* options = context.template get_if<Options>();
    return options ? options->offset : 0;
}

// Both methods deliberately require context: context-free entry points must
// supply an empty context, rather than losing this domain conversion entirely.
struct Number
{
    int value = 0;
    static Schema schema()
    {
        return {Field::Int("value")};
    }
    static Number from_config(const Config& config, const ReadContext& context)
    {
        return {config.get<int>("value") + offset(context)};
    }
    Config to_config(const WriteContext& context) const
    {
        return Config(make_table({{"value", value - offset(context)}}), schema());
    }
};

auto integer_conversion()
{
    return make_converter<int>([](ValueView input, const ReadContext& context)
                               { return input.as<int>() + offset(context); },
                               [](int value, const WriteContext& context)
                               { return to_value(value - offset(context)); });
}

struct Node
{
    int value = 0;
    std::vector<Node> children;
};
auto node_binding()
{
    return bind<Node>()
        .field(Field::Int("value"), member(&Node::value).convert_with(integer_conversion()))
        .field(Field::Array("children", Schema::self).default_empty(), &Node::children);
}

const RecordBinding<Node>& deferred_node_binding()
{
    static const auto binding =
        bind<Node>()
            .field(Field::Int("value"), member(&Node::value).convert_with(integer_conversion()))
            .field(
                Field::Array("children", Schema::self).default_empty(),
                member(&Node::children).convert_with(defer_converter<Node>(deferred_node_binding)));
    return binding;
}

struct TemporaryFile
{
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("tiny-schema-context-" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + ".toml");
    ~TemporaryFile()
    {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
};
}  // namespace

namespace context_test
{
struct Collection
{
    std::vector<Number> values;
};
}  // namespace context_test

template <>
struct tiny_schema::converter<context_test::Collection>
{
    context_test::Collection read(ValueView input, const ReadContext& context = {}) const
    {
        return read(input, converter<Number>{}, context);
    }
    Value write(const context_test::Collection& value, const WriteContext& context = {}) const
    {
        return write(value, converter<Number>{}, context);
    }
    template <typename Conversion>
        requires detail::ReadableAs<Number, Conversion>
    context_test::Collection read(ValueView input, const Conversion& conversion,
                                  const ReadContext& context) const
    {
        return {input.as<std::vector<Number>>(conversion, context)};
    }
    template <typename Conversion>
        requires detail::WritableAs<Number, Conversion>
    Value write(const context_test::Collection& value, const Conversion& conversion,
                const WriteContext& context) const
    {
        return to_value(value.values, conversion, context);
    }
};

TEST_CASE("Conversion contexts borrow distinct application options and reject temporaries")
{
    static_assert(std::is_constructible_v<ReadContext, Options&>);
    static_assert(std::is_constructible_v<WriteContext, const Options&>);
    static_assert(!std::is_constructible_v<ReadContext, Options>);
    static_assert(!std::is_constructible_v<ReadContext, WriteContext&>);
    static_assert(ValueConverterFor<converter<Number>, Number>);
    const Options options{10};
    Service service;
    ReadContext context{options, service};
    const auto copy = context;
    CHECK(copy.get_if<Options>() == &options);
    CHECK(copy.get_if<const Options>() == &options);
    CHECK(copy.get_if<Service>() == &service);
    CHECK(*copy.get_if<Service>()->token == 42);
    CHECK(copy.get_if<int>() == nullptr);
    CHECK(ReadContext{}.get_if<Options>() == nullptr);
    const Options replacement{20};
    const auto child = context.with(replacement);
    CHECK(child.get_if<Options>() == &replacement);
    CHECK(child.get_if<Service>() == &service);
    CHECK(context.get_if<Options>() == &options);
}

TEST_CASE("One binding uses independent contexts through nested records maps vectors and optionals")
{
    struct Group
    {
        std::map<std::string, std::vector<Number>> entries;
    };
    struct Settings
    {
        Group group;
        std::optional<Number> extra;
    };
    const auto group = bind<Group>().field(
        Field::Map("entries", Type::array(Type::table(Number::schema()))), &Group::entries);
    const auto binding =
        bind<Settings>()
            .field(Field::Table("group", group.schema()),
                   member(&Settings::group).convert_with(group))
            .field(Field::Table("extra", Number::schema()).optional(), &Settings::extra);
    const Settings original{{{{"a", {{1}, {2}}}}}, Number{3}};
    const auto config = binding.to_config(original);
    const Options first{10}, second{20};
    const auto a = binding.from_config(config, ReadContext{first});
    const auto b = binding.from_config(config, ReadContext{second});
    CHECK(a.group.entries.at("a")[1].value == 12);
    CHECK(b.group.entries.at("a")[1].value == 22);
    CHECK(a.extra->value == 13);
    CHECK(binding.from_config(config).extra->value == 3);
    const auto saved = binding.to_config(a, WriteContext{first});
    CHECK(binding.from_config(saved).group.entries.at("a")[1].value == 2);
    CHECK(config.get<Number>("extra", ReadContext{second}).value == 23);
    CHECK_FALSE(config.get<std::optional<Number>>("missing", ReadContext{first}));
}

TEST_CASE("Explicit element policies forward contexts through fixed arrays maps and null optionals")
{
    const Options options{7};
    const ReadContext read{options};
    const WriteContext write{options};
    using Entries = std::unordered_map<std::string, std::array<std::optional<int>, 2>>;
    const Entries values{{"a", {8, std::nullopt}}};
    const auto conversion = integer_conversion();
    const auto encoded = to_value(values, conversion, write);
    const auto plain = ValueView(encoded).as<Entries>();
    CHECK(plain.at("a")[0] == 1);
    CHECK_FALSE(plain.at("a")[1]);
    CHECK(ValueView(encoded).as<Entries>(conversion, read).at("a")[0] == 8);
    const Value number{1};
    CHECK(ValueView(number).as<int>(read) == 1);  // Ordinary scalar conversion ignores options.
}

TEST_CASE("Context reaches recursive and deferred binding conversions")
{
    const Options options{10};
    const Node original{1, {{2, {{3, {}}}}}};
    for (const auto& binding : {node_binding(), deferred_node_binding()})
    {
        const auto plain = binding.to_config(original);
        const auto loaded = binding.from_config(plain, ReadContext{options});
        CHECK(loaded.children[0].children[0].value == 13);
        const auto saved = binding.to_config(loaded, WriteContext{options});
        CHECK(binding.from_config(saved).children[0].children[0].value == 3);
    }
}

TEST_CASE("Tagged storage passes context to payload construction and serialization")
{
    const Options options{5};
    const auto payload = bind<Node>().field(
        Field::Int("value"), member(&Node::value).convert_with(integer_conversion()));
    const auto binding = tagged<std::variant<Node>>("kind").add_case("node", payload);
    const Config config(make_table({{"kind", "node"}, {"value", 1}}), binding.schema());
    const auto loaded = binding.from_config(config, ReadContext{options});
    CHECK(std::get<Node>(loaded).value == 6);
    CHECK(binding.to_config(loaded, WriteContext{options}).get<int>("value") == 1);
    const auto encoded = to_value(std::vector{loaded}, binding, WriteContext{options});
    CHECK(std::get<Node>(ValueView(encoded).as<std::vector<std::variant<Node>>>(
                             binding, ReadContext{options})[0])
              .value == 6);
}

TEST_CASE("Initialize load_from and construct receive the same per-call context")
{
    struct Settings
    {
        explicit Settings(int seed) : seed(seed) {}
        int seed;
        int value = 0;
    };
    const Options options{9};
    const auto initialized =
        bind<Settings>()
            .field(
                Field::Int("value"),
                member(&Settings::value)
                    .load_from([](TableView input, const ReadContext& context)
                               { return input["value"].as<int>(integer_conversion(), context); }))
            .initialize([](const Config&, const ReadContext& context)
                        { return Settings{offset(context)}; });
    const Config config(make_table({{"value", 1}}), initialized.schema());
    const auto loaded = initialized.from_config(config, ReadContext{options});
    CHECK(loaded.seed == 9);
    CHECK(loaded.value == 10);
    const auto constructed = bind<Settings>(initialized.schema())
                                 .construct(
                                     [](const Config& input, const ReadContext& context)
                                     {
                                         Settings result{offset(context)};
                                         result.value =
                                             input.get<int>("value", integer_conversion(), context);
                                         return result;
                                     });
    CHECK(constructed.from_config(config, ReadContext{options}).value == 10);
}

TEST_CASE("Context-aware conversion failures preserve nested field locations and original causes")
{
    const auto failing = make_converter<int>(
        [](ValueView, const ReadContext& context) -> int
        {
            if (!context.get_if<Options>())
                throw Error("Missing application load options");
            throw std::runtime_error("Cannot resolve application identifier");
        },
        [](int value) { return to_value(value); });
    struct Settings
    {
        std::vector<int> values;
    };
    const auto binding = bind<Settings>().field(Field::Int("values").array(),
                                                member(&Settings::values).convert_with(failing));
    const Config config(make_table({{"values", std::vector{1}}}), binding.schema());
    const Options options;
    for (const auto& context : {ReadContext{}, ReadContext{options}})
    {
        try
        {
            binding.from_config(config, context);
            FAIL("Expected failure");
        }
        catch (const Error& error)
        {
            const auto report = format_error(error);
            CHECK(report.find("values[0]") != std::string::npos);
            CHECK(report.find(context.get_if<Options>()
                                  ? "Cannot resolve application identifier"
                                  : "Missing application load options") != std::string::npos);
        }
    }
}

TEST_CASE("TOML entry points and value builders forward application context")
{
    const Options options{10};
    const ReadContext read{options};
    const WriteContext write{options};
    TemporaryFile file;
    tiny_schema::toml::write_file(Number{11}, file.path.string(), write);
    CHECK(tiny_schema::toml::load<Number>(file.path.string(), read).value == 11);
    CHECK(tiny_schema::toml::load<Number>(file.path.string(), Number::schema(), read).value == 11);
    CHECK(tiny_schema::toml::to_table(Number{11}, write)["value"].value<int>() == 1);
    CHECK(tiny_schema::toml::to_string(Number{11}, write).find("value = 1") != std::string::npos);
    const auto binding = node_binding();
    tiny_schema::toml::write_file(Node{11, {}}, file.path.string(), binding, write);
    CHECK(tiny_schema::toml::load(file.path.string(), binding, read).value == 11);
    CHECK(
        tiny_schema::toml::load<Node>(file.path.string(), binding.schema(), binding, read).value ==
        11);
    std::array<Number, 2> numbers{{{11}, {12}}};
    const auto array = make_array(numbers.size(), [&](auto i) { return numbers[i]; }, write);
    CHECK(ValueView(array).as<std::vector<Number>>(read)[1].value == 12);
    const auto tensor = make_tensor(std::span{numbers}, std::array<std::size_t, 1>{2}, write);
    CHECK(ValueView(tensor).as<std::vector<Number>>(read)[0].value == 11);
    const auto span = to_value(std::span{numbers}, write);
    CHECK(ValueView(span).as<std::vector<Number>>(read)[0].value == 11);
}

TEST_CASE("Contextual overloads take precedence without replacing explicit whole-value converters")
{
    struct Conversion
    {
        std::vector<int> read(ValueView) const
        {
            return {1};
        }
        std::vector<int> read(ValueView, const ReadContext& context) const
        {
            return {offset(context)};
        }
        Value write(const std::vector<int>&) const
        {
            return to_value(std::vector{1});
        }
        Value write(const std::vector<int>&, const WriteContext& context) const
        {
            return to_value(std::vector{offset(context)});
        }
    };
    const Options options{42};
    const Value input = to_value(std::vector{7, 8});
    CHECK(ValueView(input).as<std::vector<int>>(Conversion{}, ReadContext{options}) ==
          std::vector{42});
    const auto output = to_value(std::vector{7, 8}, Conversion{}, WriteContext{options});
    CHECK(ValueView(output).as<std::vector<int>>() == std::vector{42});
}

TEST_CASE("Custom containers compose explicit element policies with per-call options")
{
    const Options options{10};
    const ReadContext read{options};
    const WriteContext write{options};
    const std::vector<context_test::Collection> original{{{{11}, {12}}}};
    const auto encoded = to_value(original, write);
    CHECK(ValueView(encoded).as<std::vector<context_test::Collection>>(read)[0].values[1].value ==
          12);
    const auto scalars =
        make_converter<Number>([](ValueView input, const ReadContext& context)
                               { return Number{input.as<int>() + offset(context)}; },
                               [](const Number& value, const WriteContext& context)
                               { return to_value(value.value - offset(context)); });
    const auto scalar_output = to_value(original, scalars, write);
    CHECK(ValueView(scalar_output).as<std::vector<std::vector<int>>>()[0][1] == 2);
    CHECK(ValueView(scalar_output)
              .as<std::vector<context_test::Collection>>(scalars, read)[0]
              .values[1]
              .value == 12);
}
