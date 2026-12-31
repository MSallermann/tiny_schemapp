#include "value_test_helpers.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <limits>

#include <tiny_schema++/tiny_schema.hpp>

#include "../examples/simulation_settings.hpp"

using namespace tiny_schema;

namespace schema_toml = tiny_schema::toml;

std::string write_from_other_translation_unit(const Config& parameters);

namespace
{
struct SerializableEntry
{
    int count;

    static Schema schema()
    {
        return {Field::Int("count").min(1),
                Field::String("label").default_value(Scalar{std::string{"entry"}})};
    }

    Config to_config() const
    {
        return {make_table({{"count", count}}), schema()};
    }
};

struct SerializableGroup
{
    std::vector<SerializableEntry> entries;
    std::map<std::string, SerializableEntry> named;

    Config to_config() const
    {
        return {make_table({{"entries", entries}, {"named", named}}),
                Schema{Field::Table("entries", SerializableEntry::schema()).array(),
                       Field::Map("named", SerializableEntry::schema())}};
    }
};

struct MoleculeFrameSettings
{
    std::string kind;
    int i = 0;
    int j = 1;
    int k = 2;

    static Schema schema()
    {
        return Schema::Tagged("kind",
                              {{"none", Schema{}},
                               {"three_atom", Schema{Field::Int("i").min(0), Field::Int("j").min(0),
                                                     Field::Int("k").min(0).default_value(2)}}});
    }

    static MoleculeFrameSettings from_config(const Config& config)
    {
        MoleculeFrameSettings result{config.get<std::string>("kind")};
        if (result.kind == "three_atom")
        {
            result.i = config.get<int>("i");
            result.j = config.get<int>("j");
            result.k = config.get<int>("k");
        }
        return result;
    }

    Config to_config() const
    {
        if (kind == "none")
            return Config(make_table({{"kind", kind}}), schema());
        return Config(make_table({{"kind", kind}, {"i", i}, {"j", j}, {"k", k}}), schema());
    }
};

// Loading requires neither to_config() nor a default constructor.
struct LoadOnlySettings
{
    int value;

    explicit LoadOnlySettings(int value) : value(value) {}

    static Schema schema()
    {
        return {Field::Int("value").min(1).default_value(7)};
    }

    static LoadOnlySettings from_config(const Config& config)
    {
        return LoadOnlySettings{config.get<int>("value")};
    }
};

struct FailingSettings
{
    static Schema schema()
    {
        return {};
    }

    static FailingSettings from_config(const Config&)
    {
        throw std::runtime_error("domain construction failed");
    }
};

template <typename T>
concept CanLoadToml = requires { schema_toml::load<T>("input.toml"); };

// A readable type without schema() still supports explicitly supplied schemas.
template <typename T>
concept CanLoadTomlWithSchema =
    requires(const Schema& schema) { schema_toml::load<T>("input.toml", schema); };

static_assert(CanLoadTomlWithSchema<Config>);
static_assert(!CanLoadToml<Config>);
static_assert(!CanLoadTomlWithSchema<SerializableGroup>);

static_assert(CanLoadToml<LoadOnlySettings>);
static_assert(!CanLoadToml<int>);
static_assert(!CanLoadToml<SerializableGroup>);

struct TemporaryDirectory
{
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("tiny-schemapp-writing-" +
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

const auto nested_input = R"toml(
integer = 42
float = 42.0
enabled = true
disabled = false
text = "quotes: \" and \\ backslash\nnew line\ttab; unicode: α"
"key.with.dots" = "literal key"
"" = "empty key"
labels = ["first", "second"]
empty_array = []
empty_table = {}
empty_tables = [{}, {}]
matrix = [[1.0, 2.0], [], [3.0]]
nested_tables = [[{value = 1}], [{value = 2}]]
mixed = [1, "two", true, {nested = [3.0, 4.0]}]

[output]
file = "trajectory.xyz"
[output.options]
every = 100

[[moves]]
kind = "translate"
amplitude = 0.1
[[moves]]
kind = "pivot"
amplitude = 0.5

[presets."gentle.move"]
kind = "translate"
amplitude = 0.01
[presets.large]
kind = "translate"
amplitude = 1.0
)toml";
}  // namespace

TEST_CASE("TOML output round-trips all raw shapes and escaped keys and strings")
{
    const auto expected = ::toml::parse(nested_input);
    const auto raw = schema_toml::to_raw_parameters(expected);
    const auto tree = schema_toml::to_table(raw);
    CHECK(tree == expected);

    const auto text = schema_toml::to_string(raw);
    const auto reparsed = ::toml::parse(text);
    CHECK(reparsed == expected);
    CHECK(schema_toml::to_table(schema_toml::to_raw_parameters(reparsed)) == expected);
    CHECK(reparsed["integer"].is_integer());
    CHECK(reparsed["float"].is_floating_point());

    // Conversion owns its data and cannot mutate the raw input.
    auto modified = schema_toml::to_table(raw);
    modified.insert_or_assign("integer", 7);
    CHECK(read_value<int>(raw.at("integer"), "integer") == 42);

    const TableValue with_nul{{"text", Scalar{std::string{"a\0b", 3}}}};
    CHECK(::toml::parse(schema_toml::to_string(with_nul))["text"].value<std::string>() ==
          std::string{"a\0b", 3});
    CHECK(::toml::parse(schema_toml::to_string(TableValue{})).empty());
}

TEST_CASE("TOML output preserves numeric boundaries and floating-point precision")
{
    for (const std::int64_t value : {std::numeric_limits<std::int64_t>::min(), INT64_C(0),
                                     INT64_C(5000000000), std::numeric_limits<std::int64_t>::max()})
    {
        const TableValue raw{{"value", Scalar{value}}};
        const auto restored =
            schema_toml::to_raw_parameters(::toml::parse(schema_toml::to_string(raw)));
        CHECK(read_value<std::int64_t>(restored.at("value"), "value") == value);
    }
    for (const auto bits :
         {UINT64_C(0), UINT64_C(0x8000000000000000), UINT64_C(0x3ff0000000000001),
          UINT64_C(0x3fb999999999999a), UINT64_C(0x0010000000000000), UINT64_C(0x7fefffffffffffff)})
    {
        CAPTURE(bits);
        const TableValue raw{{"value", Scalar{std::bit_cast<double>(bits)}}};
        const auto restored =
            schema_toml::to_raw_parameters(::toml::parse(schema_toml::to_string(raw)));
        const auto value = read_value<double>(restored.at("value"), "value");
        CHECK(std::bit_cast<std::uint64_t>(value) == bits);
    }
}

TEST_CASE("Validated TOML output includes defaults throughout nested containers")
{
    const Schema child_schema{Field::Int("count").default_value(5)};
    const Schema schema{
        Field::Bool("enabled").default_value(true), Field::String("labels").array().default_empty(),
        Field::Table("child", child_schema), Field::Table("entries", child_schema).array(),
        Field::Map("named", child_schema)};
    const auto raw = schema_toml::to_raw_parameters(::toml::parse(R"(
child = {}
entries = [{}, {count = 9}]
named = {first = {}, second = {count = 7}}
)"));
    const Config config(raw, schema);
    const auto tree = schema_toml::to_table(config);
    CHECK(tree["enabled"].value<bool>() == true);
    CHECK(tree["labels"].is_array());
    CHECK(tree["child"]["count"].value<int>() == 5);
    CHECK(tree["entries"][0]["count"].value<int>() == 5);
    CHECK(tree["named"]["first"]["count"].value<int>() == 5);
    CHECK_FALSE(schema_toml::to_table(raw).contains("enabled"));

    const auto restored_raw =
        schema_toml::to_raw_parameters(::toml::parse(schema_toml::to_string(config)));
    const Config restored(restored_raw, schema);
    CHECK(schema_toml::to_table(restored) == tree);
    CHECK(::toml::parse(write_from_other_translation_unit(config)) == tree);
}

TEST_CASE("TOML file output creates and overwrites files for raw and validated values")
{
    TemporaryDirectory directory;
    const auto filename = (directory.path / "output.toml").string();
    const auto raw = schema_toml::to_raw_parameters(::toml::parse(nested_input));
    schema_toml::write_file(raw, filename);
    CHECK(schema_toml::to_table(schema_toml::from_file(filename)) == schema_toml::to_table(raw));

    const Schema schema{Field::Int("steps").default_value(10)};
    const Config config({}, schema);
    schema_toml::write_file(config, filename);
    CHECK(schema_toml::to_table(schema_toml::from_file(filename)) == schema_toml::to_table(config));

    schema_toml::write_file(TableValue{}, filename);
    CHECK(schema_toml::from_file(filename).empty());
}

TEST_CASE("TOML writers accept domain objects and include nested defaults")
{
    const SerializableGroup group{{{2}, {3}}, {{"preset", {4}}}};
    const auto expected = ::toml::parse(R"toml(
entries = [{count = 2, label = "entry"}, {count = 3, label = "entry"}]
named = {preset = {count = 4, label = "entry"}}
)toml");

    CHECK(schema_toml::to_table(group) == expected);
    CHECK(::toml::parse(schema_toml::to_string(group)) == expected);

    TemporaryDirectory directory;
    const auto filename = (directory.path / "group.toml").string();
    schema_toml::write_file(group, filename);
    CHECK(::toml::parse_file(filename) == expected);
}

TEST_CASE("Invalid domain objects fail before a TOML file is created or overwritten")
{
    const SerializableGroup invalid{{{2}, {0}}, {}};
    CHECK_THROWS_AS(schema_toml::to_table(invalid), Error);
    CHECK_THROWS_AS(schema_toml::to_string(invalid), Error);

    TemporaryDirectory directory;
    const auto filename = (directory.path / "group.toml").string();
    CHECK_THROWS_AS(schema_toml::write_file(invalid, filename), Error);
    CHECK_FALSE(std::filesystem::exists(filename));

    const auto original = make_table({{"keep", "original"}});
    schema_toml::write_file(original, filename);
    CHECK_THROWS_AS(schema_toml::write_file(invalid, filename), Error);
    CHECK(::toml::parse_file(filename) == schema_toml::to_table(original));
}

TEST_CASE("Typed TOML loading validates and defaults before constructing an object")
{
    TemporaryDirectory directory;
    const auto filename = (directory.path / "settings.toml").string();
    schema_toml::write_file(TableValue{}, filename);
    CHECK(schema_toml::load<LoadOnlySettings>(filename).value == 7);

    schema_toml::write_file(make_table({{"value", 9}}), filename);
    CHECK(schema_toml::load<LoadOnlySettings>(filename).value == 9);
}

TEST_CASE("Typed TOML loading reports filename and preserves underlying failures")
{
    TemporaryDirectory directory;
    const auto filename = (directory.path / "settings.toml").string();
    std::string input;
    std::string reason;
    bool create_file = true;

    SUBCASE("missing file")
    {
        create_file = false;
        reason = "parse";
    }
    SUBCASE("malformed TOML")
    {
        input = "value = [";
        reason = "parse";
    }
    SUBCASE("unsupported TOML value")
    {
        input = "value = 2026-12-24";
        reason = "Unsupported scalar";
    }
    SUBCASE("integer overflow")
    {
        input = "value = 9223372036854775808";
        reason = "parse";
    }
    SUBCASE("wrong scalar type")
    {
        input = "value = 1.0";
        reason = "expected an integer";
    }
    SUBCASE("failed constraint")
    {
        input = "value = 0";
        reason = "expected a value >= 1, got 0";
    }
    SUBCASE("unknown field")
    {
        input = "typo = 1";
        reason = "typo";
    }

    if (create_file)
    {
        std::ofstream output(filename);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << input;
        output.close();
    }

    try
    {
        (void)schema_toml::load<LoadOnlySettings>(filename);
        FAIL("Expected loading to fail");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()}.find(filename) != std::string::npos);
        CHECK(format_error(error).find(reason) != std::string::npos);
        CHECK_THROWS_AS(std::rethrow_if_nested(error), std::exception);
    }
}

TEST_CASE("Typed TOML loading preserves domain construction errors")
{
    TemporaryDirectory directory;
    const auto filename = (directory.path / "settings.toml").string();
    schema_toml::write_file(TableValue{}, filename);
    try
    {
        (void)schema_toml::load<FailingSettings>(filename);
        FAIL("Expected domain construction to fail");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()}.find(filename) != std::string::npos);
        CHECK(format_error(error).find("domain construction failed") != std::string::npos);
        // Loading uses ValueView conversion, which adds field context around the domain cause.
        try
        {
            std::rethrow_if_nested(error);
            FAIL("Expected conversion context");
        }
        catch (const Error& conversion_error)
        {
            CHECK(std::string{conversion_error.what()} == "<root>: construction failed.");
            CHECK_THROWS_WITH_AS(std::rethrow_if_nested(conversion_error),
                                 "domain construction failed", std::runtime_error);
        }
    }
}

TEST_CASE("Simulation settings round-trip through the documented typed workflow")
{
    using simulation_example::SimulationSettings;
    const auto input = std::string{TINY_SCHEMA_EXAMPLE_INPUT_DIR} + "/simulation.toml";
    auto settings = schema_toml::load<SimulationSettings>(input);
    CHECK(settings.steps == INT64_C(5000000000));
    CHECK(settings.seed == INT64_C(4294967296));
    CHECK(settings.temperature == 300.0);
    CHECK(settings.output.file == "trajectory.xyz");
    CHECK(settings.output.every == 100);
    REQUIRE(settings.moves.size() == 1);
    CHECK(settings.moves[0].kind == "translate");
    CHECK(settings.moves[0].amplitude == 0.1);
    CHECK(settings.presets.at("standard").amplitude == 0.1);
    CHECK(settings.box ==
          std::vector<std::vector<double>>{{10.0, -10.0, 0.0}, {0.0, 10.0, 0.0}, {0.0, 0.0, 10.0}});
    CHECK_FALSE(settings.initial_state_file.has_value());

    // Both mappings must preserve every effective field, not just those asserted above.
    const Config normalized(schema_toml::from_file(input), SimulationSettings::schema());
    CHECK(schema_toml::to_table(settings) == schema_toml::to_table(normalized));

    SUBCASE("optional field absent") {}
    SUBCASE("optional field present")
    {
        settings.initial_state_file = "initial.xyz";
    }
    SUBCASE("optional field present but empty")
    {
        settings.initial_state_file = "";
    }

    TemporaryDirectory directory;
    const auto saved = (directory.path / "effective.toml").string();
    schema_toml::write_file(settings, saved);
    const auto restored = schema_toml::load<SimulationSettings>(saved);
    CHECK(restored == settings);
    CHECK(schema_toml::from_file(saved).contains("initial_state_file") ==
          settings.initial_state_file.has_value());
    CHECK(schema_toml::to_string(restored) == schema_toml::to_string(settings));
}

TEST_CASE("Simulation example enforces tensor shape, version, and cross-field rules")
{
    using simulation_example::SimulationSettings;
    const auto input = std::string{TINY_SCHEMA_EXAMPLE_INPUT_DIR} + "/simulation.toml";
    auto raw = schema_toml::from_file(input);
    SUBCASE("wrong tensor extent")
    {
        raw.at("box").get<ArrayValue>()[1].get<ArrayValue>().pop_back();
    }
    SUBCASE("unsupported version")
    {
        raw.at("config_version") = to_value(2);
    }
    SUBCASE("missing version")
    {
        raw.erase("config_version");
    }
    SUBCASE("output interval exceeds steps")
    {
        raw.at("steps") = to_value(1);
    }

    TemporaryDirectory directory;
    const auto filename = (directory.path / "invalid.toml").string();
    schema_toml::write_file(raw, filename);
    CHECK_THROWS_AS(schema_toml::load<SimulationSettings>(filename), Error);
}

TEST_CASE("TOML file output reports open failures with filename and nested I/O error")
{
    TemporaryDirectory directory;
    const auto filename = (directory.path / "missing-parent" / "output.toml").string();
    try
    {
        schema_toml::write_file(TableValue{}, filename);
        FAIL("Expected file output to fail");
    }
    catch (const Error& error)
    {
        CHECK(std::string{error.what()} == "Error when trying to write " + filename);
        CHECK_THROWS_AS(std::rethrow_if_nested(error), std::ios_base::failure);
    }
    CHECK_THROWS_AS(schema_toml::write_file(TableValue{}, directory.path.string()), Error);
}

#ifdef __linux__
TEST_CASE("TOML file output reports buffered write failures")
{
    // /dev/full accepts opening but fails when buffered data is written on close.
    const TableValue raw{{"value", Scalar{42}}};
    CHECK_THROWS_WITH_AS(schema_toml::write_file(raw, "/dev/full"),
                         "Error when trying to write /dev/full", Error);
}
#endif

TEST_CASE("Strided tensors round trip through TOML")
{
    const double buffer[]{1, 2, 3, -1, 4, 5, 6, -1};
    const auto raw =
        make_table({{"matrix", make_tensor(std::span{buffer}, std::array<std::size_t, 2>{2, 3},
                                           std::array<std::size_t, 2>{4, 1})}});
    const Schema schema{Field::Float("matrix").tensor({2, 3})};
    const Config config(raw, schema);
    const auto restored_raw =
        schema_toml::to_raw_parameters(::toml::parse(schema_toml::to_string(config)));
    const Config restored(restored_raw, schema);
    const auto matrix = restored.get<Tensor<double, 2>>("matrix");
    CHECK(matrix.shape() == std::array<std::size_t, 2>{2, 3});
    CHECK(matrix.data() == std::vector<double>{1, 2, 3, 4, 5, 6});
    CHECK(schema_toml::to_string(make_table({{"matrix", matrix}})) ==
          schema_toml::to_string(config));
}

TEST_CASE("TOML tensor diagnostics retain filenames without repeating traversal context")
{
    struct Settings
    {
        std::vector<std::vector<double>> positions;
    };
    const auto binding = bind<Settings>().field(
        Field::Float("positions").tensor({Extent::Dynamic, 3}), &Settings::positions);
    TemporaryDirectory directory;
    const auto filename = (directory.path / "tensor.toml").string();
    std::vector<std::vector<double>> positions;
    std::string expected;
    SUBCASE("one invalid row")
    {
        positions = {{1, 2, 3}, {4, 5}};
        expected =
            "positions[1]: expected 3 elements, got 2.\n"
            "    Expected shape: [*, 3] (* means any length).";
    }
    SUBCASE("multiple invalid rows")
    {
        positions = {{1}, {2, 3}};
        expected =
            "Configuration validation failed (2 errors):\n"
            "    positions[0]: expected 3 elements, got 1.\n"
            "      Expected shape: [*, 3] (* means any length).\n"
            "    positions[1]: expected 3 elements, got 2.\n"
            "      Expected shape: [*, 3] (* means any length).";
    }
    schema_toml::write_file(make_table({{"positions", positions}}), filename);

    const auto check = [&](auto load)
    {
        try
        {
            load();
            FAIL("Expected the short row to be rejected");
        }
        catch (const Error& error)
        {
            CHECK(std::string{error.what()}.find(filename) != std::string::npos);
            CHECK(format_error(error) == "Error when loading configuration from " + filename +
                                             "\n  caused by: " + expected);
        }
    };
    check([&] { return schema_toml::load(filename, binding); });
    check([&] { return schema_toml::load<Settings>(filename, binding.schema(), binding); });
}

TEST_CASE("Root tagged schemas round trip without a wrapper table")
{
    const auto raw =
        schema_toml::to_raw_parameters(::toml::parse("kind = 'three_atom'\ni = 0\nj = 1\n"));
    const Config config(raw, MoleculeFrameSettings::schema());
    const auto frame = MoleculeFrameSettings::from_config(config);
    CHECK(frame.k == 2);
    const auto text = schema_toml::to_string(frame.to_config());
    const auto parsed = ::toml::parse(text);
    CHECK(parsed["kind"].value<std::string>() == "three_atom");
    CHECK(parsed["i"].value<int>() == 0);
    CHECK(parsed["j"].value<int>() == 1);
    CHECK(parsed["k"].value<int>() == 2);
    CHECK(parsed.size() == 4);
    const Config restored(schema_toml::to_raw_parameters(parsed), MoleculeFrameSettings::schema());
    CHECK(restored.get<int>("k") == 2);

    const Schema collection{Field::Table("frames", MoleculeFrameSettings::schema()).array(),
                            Field::Map("named", MoleculeFrameSettings::schema())};
    const std::vector<MoleculeFrameSettings> frames{{"none"}, {"three_atom", 3, 4, 5}};
    const Config grouped(
        make_table({{"frames", frames},
                    {"named", std::map<std::string, MoleculeFrameSettings>{{"first", frames[1]}}}}),
        collection);
    const auto loaded = grouped.get<std::vector<MoleculeFrameSettings>>("frames");
    REQUIRE(loaded.size() == 2);
    CHECK(loaded[0].kind == "none");
    CHECK(loaded[1].k == 5);
    CHECK(grouped.get<std::unordered_map<std::string, MoleculeFrameSettings>>("named")
              .at("first")
              .j == 4);
}

namespace converter_regression
{
struct Entry
{
    int value;
    static Schema schema()
    {
        return {Field::Int("value")};
    }
    static Entry from_config(const Config&)
    {
        return {-1};
    }
    Config to_config() const
    {
        return Config(make_table({{"value", -1}}), schema());
    }
};
}  // namespace converter_regression
namespace tiny_schema
{
template <>
struct converter<converter_regression::Entry>
{
    converter_regression::Entry read(ValueView view) const
    {
        return {view.as_table()["value"].as<int>()};
    }
    Value write(const converter_regression::Entry& entry) const
    {
        return make_table_value({{"value", entry.value}});
    }
};
}  // namespace tiny_schema

TEST_CASE("TOML helpers use the same external converter as value conversion")
{
    using converter_regression::Entry;
    const Entry entry{7};
    const auto raw = to_value(entry);
    CHECK(ValueView(raw).as_table()["value"].as<int>() == 7);
    CHECK(schema_toml::to_table(entry)["value"].value<int>() == 7);
    CHECK(::toml::parse(schema_toml::to_string(entry))["value"].value<int>() == 7);
    TemporaryDirectory directory;
    const auto filename = (directory.path / "converter.toml").string();
    schema_toml::write_file(entry, filename);
    CHECK(schema_toml::load<Entry>(filename).value == 7);
}

TEST_CASE("TOML helpers accept local converters for unmodified application types")
{
    struct Entry
    {
        int value;
    };
    const auto conversion = bind<Entry>().field(Field::Int("value").min(1), &Entry::value);
    const Entry entry{9};
    CHECK(schema_toml::to_table(entry, conversion)["value"].value<int>() == 9);
    CHECK(::toml::parse(schema_toml::to_string(entry, conversion))["value"].value<int>() == 9);
    TemporaryDirectory directory;
    const auto filename = (directory.path / "local-converter.toml").string();
    schema_toml::write_file(entry, filename, conversion);
    CHECK(schema_toml::load<Entry>(filename, conversion.schema(), conversion).value == 9);
    CHECK_THROWS_AS(schema_toml::write_file(Entry{0}, filename, conversion), Error);
    CHECK(schema_toml::load<Entry>(filename, conversion.schema(), conversion).value == 9);
    CHECK_THROWS_AS(schema_toml::write_file(42, filename), Error);
    CHECK(schema_toml::load<Entry>(filename, conversion.schema(), conversion).value == 9);
}

TEST_CASE("TOML binding loads validate once and retain independent explicit schemas")
{
    struct Entry
    {
        int value;
    };
    int validations = 0;
    int constructions = 0;
    auto binding = bind<Entry>()
                       .field(Field::Int("value").min(1).default_value(7), &Entry::value)
                       .add_validator([&](const Config&) { ++validations; })
                       .construct(
                           [&](const Config& config)
                           {
                               ++constructions;
                               return Entry{config.get<int>("value")};
                           });
    TemporaryDirectory directory;
    const auto filename = (directory.path / "binding.toml").string();
    schema_toml::write_file(make_table({}), filename);
    CHECK(schema_toml::load(filename, binding).value == 7);
    CHECK(validations == 1);
    CHECK(constructions == 1);

    schema_toml::write_file(make_table({{"value", 9}}), filename);
    const Schema stricter{Field::Int("value").max(8)};
    CHECK_THROWS_AS(schema_toml::load<Entry>(filename, stricter, binding), Error);
    CHECK(constructions == 1);
    schema_toml::write_file(make_table({{"value", 0}}), filename);
    const Schema looser{Field::Int("value")};
    CHECK_THROWS_AS(schema_toml::load<Entry>(filename, looser, binding), Error);
    CHECK_THROWS_AS(schema_toml::load(filename, binding), Error);
    CHECK(constructions == 1);
    try
    {
        (void)schema_toml::load(filename, binding);
        FAIL("Invalid binding input must fail");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error).find(filename) != std::string::npos);
        CHECK(format_error(error).find("value") != std::string::npos);
    }
}

TEST_CASE("TOML tagged binding loads validate the selected case once")
{
    struct Base
    {
        virtual ~Base() = default;
        virtual std::string_view kind() const = 0;
    };
    struct Item : Base
    {
        int value;
        std::string_view kind() const override
        {
            return "item";
        }
    };
    int payload_checks = 0;
    int tagged_checks = 0;
    auto payload = bind<Item>()
                       .field(Field::Int("value").default_value(3), &Item::value)
                       .add_validator([&](const Config&) { ++payload_checks; });
    auto binding = tagged<std::unique_ptr<Base>>("kind")
                       .add_case("item", payload)
                       .add_validator([&](const Config&) { ++tagged_checks; });
    TemporaryDirectory directory;
    const auto filename = (directory.path / "tagged.toml").string();
    schema_toml::write_file(make_table({{"kind", "item"}}), filename);
    const auto result = schema_toml::load(filename, binding);
    REQUIRE(dynamic_cast<Item*>(result.get()));
    CHECK(static_cast<Item&>(*result).value == 3);
    CHECK(payload_checks == 1);
    CHECK(tagged_checks == 1);
    schema_toml::write_file(make_table({{"kind", "unknown"}}), filename);
    CHECK_THROWS_AS(schema_toml::load(filename, binding), Error);
    CHECK(payload_checks == 1);
    CHECK(tagged_checks == 1);
}

TEST_CASE("TOML tagged roots return their selected storage type")
{
    struct Item
    {
        int value = 0;
    };
    struct LocalStorage : tagged_storage<std::any>
    {
        explicit LocalStorage(int) {}
    };
    const auto item = bind<Item>().field(Field::Int("value").default_value(5), &Item::value);
    const auto erased = tagged<std::any>("type", LocalStorage{1}).add_case("item", item);
    const auto variant = tagged<std::variant<Item>>("type").add_case("item", item);
    TemporaryDirectory directory;
    const auto filename = (directory.path / "erased.toml").string();
    schema_toml::write_file(make_table({{"type", "item"}}), filename);
    const auto loaded = schema_toml::load(filename, erased);
    static_assert(std::same_as<std::remove_cv_t<decltype(loaded)>, std::any>);
    CHECK(std::any_cast<const Item&>(loaded).value == 5);
    schema_toml::write_file(loaded, filename, erased);
    const auto restored = schema_toml::load(filename, variant);
    static_assert(std::same_as<std::remove_cv_t<decltype(restored)>, std::variant<Item>>);
    CHECK(std::get<Item>(restored).value == 5);
    schema_toml::write_file(restored, filename, variant);
    CHECK(std::any_cast<const Item&>(schema_toml::load(filename, erased)).value == 5);
}
