#include <doctest/doctest.h>
#include <tiny_schema++/tiny_schema.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>

using namespace tiny_schema;
namespace st = tiny_schema::toml;

namespace
{
struct MyConfig
{
    double value = 0.0;
    std::string name;
};
struct MyConfigSettings
{
    std::optional<std::string> path_to_config;
    MyConfig config;
    int unrelated = 0;
};

inline auto config_binding()
{
    return bind<MyConfig>()
        .field(Field::Float("value").min(0.0), &MyConfig::value)
        .field(Field::String("name").default_value("default"), &MyConfig::name);
}

// Application helper: the library has no knowledge of files or this policy.
template <class Parent, class Member, class Owner, class Loader>
RecordBinding<Parent> add_file_source(RecordBinding<Parent> target, std::string inline_key,
                                      Member Owner::* member, RecordBinding<Member> child,
                                      std::string path_key, Loader loader)
{
    target.field(Field::String(path_key).optional())
        .field(Field::Table(inline_key, child.schema()).optional(),
               tiny_schema::member(member).convert_with(child).load_from(
                   [child, inline_key, path_key, loader](TableView input) -> Member
                   {
                       if (input.contains(path_key))
                       {
                           auto path = input[path_key].template as<std::optional<std::string>>();
                           if (path)
                               return std::invoke(loader, *path, child);
                       }
                       return input[inline_key].template as<Member>(child);
                   }));

    // This is optional application policy, but also makes schema-only validation
    // reject a configuration with neither source. It performs no file I/O.
    target.add_validator(
        [inline_key, path_key](const Config& config)
        {
            auto present = [&](const std::string& key)
            { return config.contains(key) && !config.at(key).holds<Null>(); };
            if (!present(inline_key) && !present(path_key))
                throw Error("Either '" + inline_key + "' or '" + path_key + "' is required");
        });
    return target;
}

inline auto toml_loader()
{
    return [](const std::string& path, const auto& binding)
    { return tiny_schema::toml::load(path, binding); };
}

inline auto settings_binding()
{
    return add_file_source(bind<MyConfigSettings>(), "config", &MyConfigSettings::config,
                           config_binding(), "path_to_config", toml_loader())
        .field("path_to_config", &MyConfigSettings::path_to_config)
        .field(Field::Int("unrelated").default_value(42), &MyConfigSettings::unrelated);
}
struct TemporaryDirectory
{
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("tiny-schemapp-member-loading-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TemporaryDirectory()
    {
        if (!std::filesystem::create_directory(path))
            throw std::runtime_error("Could not create test directory");
    }
    ~TemporaryDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};
template <class Binding>
auto read_table(const Binding& binding, TableValue raw, std::string path = "")
{
    const Value value{std::move(raw)};
    return binding.read(ValueView(value, std::move(path)));
}

}  // namespace

TEST_CASE("file-source helpers compose with non-default parent initialization")
{
    struct Settings
    {
        explicit Settings(int dependency) : dependency(dependency) {}
        int dependency;
        MyConfig config;
    };
    int initializations = 0;
    const auto binding =
        add_file_source(bind<Settings>().initialize(
                            [&](const Config& config)
                            {
                                ++initializations;
                                return Settings{config.get<int>("dependency")};
                            }),
                        "config", &Settings::config, config_binding(), "path",
                        [&](const std::string& path, const auto& child)
                        {
                            CHECK(initializations == 1);
                            CHECK(path == "settings.toml");
                            return read_table(child, make_table({{"value", 7.0}}));
                        })
            .field(Field::Int("dependency").default_value(6), &Settings::dependency);
    const auto value = read_table(binding, make_table({{"path", "settings.toml"}}));
    CHECK(value.dependency == 6);
    CHECK(value.config.value == 7.0);
    CHECK(value.config.name == "default");
    CHECK(binding.to_config(value).get<MyConfig>("config", config_binding()).value == 7.0);
    CHECK(initializations == 1);
}

TEST_CASE("the helper keeps ordinary fields and optional path storage")
{
    int loads = 0;
    const auto binding =
        add_file_source(bind<MyConfigSettings>(), "config", &MyConfigSettings::config,
                        config_binding(), "path_to_config",
                        [&](const std::string& path, const auto& child)
                        {
                            ++loads;
                            CHECK(path == "settings.toml");
                            return read_table(child, make_table({{"value", 7.0}}));
                        })
            .field("path_to_config", &MyConfigSettings::path_to_config)
            .field(Field::Int("unrelated").default_value(42), &MyConfigSettings::unrelated);
    static_assert(
        std::same_as<std::remove_cv_t<decltype(binding)>, RecordBinding<MyConfigSettings>>);
    const auto inline_value =
        read_table(binding, make_table({{"config", make_table({{"value", 3.0}})}}));
    CHECK(inline_value.config.value == 3.0);
    CHECK(inline_value.config.name == "default");
    CHECK(inline_value.unrelated == 42);
    CHECK_FALSE(inline_value.path_to_config);
    CHECK(loads == 0);
    const auto path_value = read_table(binding, make_table({{"path_to_config", "settings.toml"}}));
    CHECK(path_value.config.value == 7.0);
    CHECK(path_value.path_to_config == "settings.toml");
    CHECK(path_value.unrelated == 42);
    CHECK(loads == 1);
    const auto saved = binding.to_config(path_value);
    CHECK(saved.get<std::string>("path_to_config") == "settings.toml");
    CHECK(saved.get<Config>("config").get<double>("value") == 7.0);
    CHECK(loads == 1);
    CHECK(binding.from_config(binding.to_config(inline_value)).config.value == 3.0);
    const auto both = read_table(binding, make_table({{"path_to_config", "settings.toml"},
                                                      {"config", make_table({{"value", 3.0}})}}));
    CHECK(both.config.value == 7.0);
    const auto null_path = read_table(
        binding,
        make_table({{"path_to_config", Value{Null{}}}, {"config", make_table({{"value", 3.0}})}}));
    CHECK(null_path.config.value == 3.0);
    CHECK_FALSE(null_path.path_to_config);
}

TEST_CASE("auxiliary declarations need no member and may be mapped later")
{
    struct Settings
    {
        MyConfig config;
    };
    const auto binding =
        add_file_source(bind<Settings>(), "config", &Settings::config, config_binding(), "path",
                        [](const auto&, const auto&) { return MyConfig{9.0, "loaded"}; });
    const auto value = read_table(binding, make_table({{"path", "file"}}));
    CHECK(value.config.value == 9.0);
    const auto output = binding.to_config(value);
    CHECK(output.contains("config"));
    CHECK_FALSE(output.contains("path"));
    CHECK(binding.from_config(output).config.name == "loaded");
    struct Number
    {
        int n = 0;
    };
    auto mapping = bind<Number>().field(Field::Int("n"));
    CHECK_THROWS_AS(mapping.field(Field::Int("n")), Error);
    CHECK(mapping.schema().fields.size() == 1);
    mapping.field("n", &Number::n);
    CHECK(read_table(mapping, make_table({{"n", 4}})).n == 4);
    CHECK_THROWS_AS(mapping.field("n", &Number::n), Error);

    const auto required = bind<Number>().field(Field::Int("input"));
    CHECK_THROWS_AS(required.to_config(Number{}), Error);
    const auto defaulted = bind<Number>().field(Field::Int("input").default_value(7));
    CHECK(defaulted.to_config(Number{}).get<int>("input") == 7);
}

TEST_CASE("validation and defaults precede readers; schema use performs no loading")
{
    int loads = 0;
    const auto binding = add_file_source(bind<MyConfigSettings>(), "config",
                                         &MyConfigSettings::config, config_binding(), "path",
                                         [&](const auto&, const auto&)
                                         {
                                             ++loads;
                                             return MyConfig{2.0, "loaded"};
                                         });
    const Config config(make_table({{"path", "example"}}), binding.schema());
    CHECK(loads == 0);
    CHECK_THROWS_AS(read_table(binding, {}), Error);
    CHECK_THROWS_AS(read_table(binding, make_table({{"path", Value{Null{}}}})), Error);
    CHECK_THROWS_AS(read_table(binding, make_table({{"path", 4}})), Error);
    CHECK_THROWS_AS(read_table(binding, make_table({{"path", "example"}, {"unknown", true}})),
                    Error);
    CHECK_THROWS_AS(read_table(binding, make_table({{"path", "example"},
                                                    {"config", make_table({{"value", -1.0}})}})),
                    Error);
    CHECK(loads == 0);
    CHECK(binding.from_config(config).config.value == 2.0);
    CHECK(loads == 1);
    struct Defaults
    {
        int result = 0;
        int factor = 0;
    };
    const auto defaults =
        bind<Defaults>()
            .field(Field::Int("result").optional(),
                   member(&Defaults::result)
                       .load_from([](TableView input) { return input["factor"].as<int>() * 2; }))
            .field(Field::Int("factor").default_value(3), &Defaults::factor);
    CHECK(read_table(defaults, {}).result == 6);
    CHECK(read_table(defaults, {}).factor == 3);
    int required_loads = 0;
    const auto required = bind<Defaults>().field(Field::Int("result"), member(&Defaults::result)
                                                                           .load_from(
                                                                               [&](TableView)
                                                                               {
                                                                                   ++required_loads;
                                                                                   return 6;
                                                                               }));
    CHECK_THROWS_AS(read_table(required, {}), Error);
    CHECK(required_loads == 0);
}

TEST_CASE("explicit readers run on missing keys; ordinary fields retain initial values")
{
    struct Settings
    {
        int ordinary = 10;
        int computed = 20;
    };
    int reads = 0;
    const auto binding = bind<Settings>()
                             .field(Field::Int("ordinary").optional(), &Settings::ordinary)
                             .field(Field::Int("computed").optional(), member(&Settings::computed)
                                                                           .load_from(
                                                                               [&](TableView)
                                                                               {
                                                                                   ++reads;
                                                                                   return 30;
                                                                               }));
    const auto value = read_table(binding, {});
    CHECK(value.ordinary == 10);
    CHECK(value.computed == 30);
    CHECK(reads == 1);
    binding.to_config(value);
    CHECK(reads == 1);
}

TEST_CASE("properties, inherited members, and write-only converters are supported")
{
    class Property
    {
        int n_ = 0;

       public:
        int get() const
        {
            return n_;
        }
        void set(int n)
        {
            n_ = n;
        }
    };
    const auto property =
        bind<Property>()
            .field(Field::Int("input"))
            .field(Field::Int("output").optional(),
                   tiny_schema::property(&Property::get, &Property::set)
                       .load_from([](TableView input) { return input["input"].as<int>(); }));
    CHECK(read_table(property, make_table({{"input", 5}})).get() == 5);
    struct Child
    {
        explicit Child(int n) : n(n) {}
        int n;
    };
    struct Writer
    {
        Value write(const Child& c) const
        {
            return to_value(c.n);
        }
    };
    struct Base
    {
        Child child{0};
    };
    struct Derived : Base
    {
    };
    const auto inherited = bind<Derived>().field(
        Field::Int("child").optional(),
        member(&Base::child).convert_with(Writer{}).load_from([](TableView) { return Child{8}; }));
    const auto result = read_table(inherited, {});
    CHECK(result.child.n == 8);
    CHECK(inherited.to_config(result).get<int>("child") == 8);
}

TEST_CASE("nested arrays and maps invoke one loader per object")
{
    int loads = 0;
    const auto child = add_file_source(bind<MyConfigSettings>(), "config",
                                       &MyConfigSettings::config, config_binding(), "path",
                                       [&](const auto&, const auto&)
                                       {
                                           ++loads;
                                           return MyConfig{4.0, "loaded"};
                                       });
    struct Parent
    {
        std::vector<MyConfigSettings> items;
        std::map<std::string, MyConfigSettings> named;
    };
    const auto parent =
        bind<Parent>()
            .field(Field::Array("items", child.schema()),
                   member(&Parent::items).convert_with(child))
            .field(Field::Map("named", child.schema()), member(&Parent::named).convert_with(child));
    const auto raw =
        make_table({{"items", ArrayValue{make_table_value({{"path", "first"}})}},
                    {"named", make_table({{"one", make_table({{"path", "second"}})}})}});
    const Config config(raw, parent.schema());
    CHECK(loads == 0);
    const auto value = parent.from_config(config);
    CHECK(loads == 2);
    CHECK(value.items.at(0).config.value == 4.0);
    CHECK(value.named.at("one").config.name == "loaded");
    const auto saved = parent.to_config(value);
    CHECK(loads == 2);
    CHECK(parent.from_config(saved).items.at(0).config.value == 4.0);
    CHECK(loads == 2);  // Path was an auxiliary input without storage.
}

TEST_CASE("recursive bindings and tagged cases retain the same binding type")
{
    struct Node
    {
        int value = 0;
        std::vector<Node> children;
    };
    const auto node =
        bind<Node>()
            .field(Field::Int("alias").optional())
            .field(
                Field::Int("value").optional(),
                member(&Node::value)
                    .load_from(
                        [](TableView input)
                        { return input[input.contains("value") ? "value" : "alias"].as<int>(); }))
            .field(Field::Array("children", Schema::self).default_empty(), &Node::children);
    const auto value = read_table(
        node,
        make_table({{"alias", 1}, {"children", ArrayValue{make_table_value({{"alias", 2}})}}}));
    CHECK(value.value == 1);
    CHECK(value.children.at(0).value == 2);
    CHECK(node.from_config(node.to_config(value)).children.at(0).value == 2);
    struct Base
    {
        virtual ~Base() = default;
        virtual std::string kind() const = 0;
    };
    struct Child : Base
    {
        int value = 0;
        std::string kind() const override
        {
            return "child";
        }
    };
    const auto child =
        bind<Child>()
            .field(Field::Int("alias").optional())
            .field(Field::Int("value").optional(),
                   member(&Child::value)
                       .load_from(
                           [](TableView input)
                           {
                               CHECK_FALSE(input.contains("kind"));
                               return input[input.contains("value") ? "value" : "alias"].as<int>();
                           }));
    const auto tagged_binding = tagged<std::unique_ptr<Base>>("kind").add_case("child", child);
    const auto tagged_value =
        read_table(tagged_binding, make_table({{"kind", "child"}, {"alias", 7}}));
    CHECK(dynamic_cast<const Child&>(*tagged_value).value == 7);
    CHECK(tagged_binding.to_config(tagged_value).get<int>("value") == 7);
}

TEST_CASE("explicit constructors still replace all automatic member loading")
{
    struct Settings
    {
        int n = 0;
    };
    int calls = 0;
    const auto binding = bind<Settings>()
                             .field(Field::Int("n").optional(), member(&Settings::n)
                                                                    .load_from(
                                                                        [&](TableView)
                                                                        {
                                                                            ++calls;
                                                                            return 2;
                                                                        }))
                             .construct([](const Config&) { return Settings{9}; });
    CHECK(read_table(binding, {}).n == 9);
    CHECK(calls == 0);
}

TEST_CASE("config-aware readers use recursive writing when no writer is supplied")
{
    struct Node
    {
        int value = 0;
        std::vector<Node> children;
    };
    const auto binding =
        bind<Node>()
            .field(Field::Int("value").default_value(1), &Node::value)
            .field(Field::Array("children", Schema::self).default_empty(),
                   member(&Node::children)
                       .load_from([](TableView) { return std::vector<Node>{{2, {}}}; }));
    const auto root = read_table(binding, {});
    CHECK(root.children.at(0).value == 2);
    const auto saved = binding.to_config(root);
    CHECK(saved["children"].as_array()[0].as_table()["value"].as<int>() == 2);
    CHECK(saved["children"].as_array()[0].as_table()["children"].as_array().empty());
}

TEST_CASE("readers own their returned value's invariants, like constructors")
{
    struct Settings
    {
        int n = 0;
    };
    const auto binding =
        bind<Settings>().field(Field::Int("n").min(0).optional(),
                               member(&Settings::n).load_from([](TableView) { return -1; }));
    const auto value = read_table(binding, {});
    CHECK(value.n == -1);  // No implicit serialization or validation of returned objects.
    CHECK_THROWS_AS(binding.to_config(value), Error);
}

TEST_CASE("returned copies own their readers and preserve sibling diagnostic paths")
{
    auto factory = []
    {
        const int offset = 3;
        struct Settings
        {
            int n = 0;
        };
        return bind<Settings>()
            .field(Field::Int("input"))
            .field(Field::Int("n").optional(),
                   member(&Settings::n)
                       .load_from([offset](TableView input)
                                  { return input["input"].as<int>() + offset; }));
    };
    const auto copied = factory();
    CHECK(read_table(copied, make_table({{"input", 4}})).n == 7);
    struct Child
    {
        int n = 0;
    };
    const auto child = bind<Child>().field(
        Field::Int("n").optional(),
        member(&Child::n).load_from([](TableView) -> int
                                    { throw std::runtime_error("reader failed"); }));
    struct Parent
    {
        std::vector<Child> items;
    };
    const auto parent = bind<Parent>().field(Field::Array("items", child.schema()),
                                             member(&Parent::items).convert_with(child));
    try
    {
        read_table(parent, make_table({{"items", ArrayValue{Value{TableValue{}}}}}));
        FAIL("expected reader failure");
    }
    catch (const Error& e)
    {
        CHECK(format_error(e).find("items[0].n") != std::string::npos);
        CHECK(format_error(e).find("reader failed") != std::string::npos);
    }
}

TEST_CASE("existing TOML loading and file-content diagnostics work unchanged")
{
    const TemporaryDirectory directory;
    const auto data_path = (directory.path / "data.toml").generic_string();
    const auto main_path = (directory.path / "main.toml").generic_string();
    const auto output_path = (directory.path / "output.toml").generic_string();
    std::ofstream(data_path) << "value = 10.0\n";
    std::ofstream(main_path) << "path_to_config = \"" << data_path << "\"\n";
    const auto binding = settings_binding();
    const auto loaded = st::load(main_path, binding);
    CHECK(loaded.config.value == 10.0);
    CHECK(loaded.path_to_config == data_path);
    CHECK(loaded.unrelated == 42);
    st::write_file(loaded, output_path, binding);
    CHECK(st::load(output_path, binding).config.value == 10.0);
    std::ofstream(data_path) << "value = -1.0\n";
    try
    {
        st::load(main_path, binding);
        FAIL("expected source constraint failure");
    }
    catch (const Error& e)
    {
        const auto report = format_error(e);
        CHECK(report.find(data_path) != std::string::npos);
        CHECK(report.find(main_path) != std::string::npos);
        CHECK(report.find("config") != std::string::npos);
        CHECK(report.find("value") != std::string::npos);
    }
}
