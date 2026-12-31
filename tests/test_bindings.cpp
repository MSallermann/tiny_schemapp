#include <doctest/doctest.h>

#include <tiny_schema++/schema.hpp>

#include "value_test_helpers.hpp"

using namespace tiny_schema;

namespace
{
template <typename Binding, typename... Args>
concept AcceptsField =
    requires(Binding binding, Args... args) { binding.field(Field::Int("value"), args...); };

struct MappingProbe
{
    int value = 0;
    int get() const
    {
        return value;
    }
    void set(int n)
    {
        value = n;
    }
};

// The public API has declarations, data-member shorthand, and named mappings.
static_assert(AcceptsField<RecordBinding<MappingProbe>>);
static_assert(AcceptsField<RecordBinding<MappingProbe>, decltype(&MappingProbe::value)>);
static_assert(!AcceptsField<RecordBinding<MappingProbe>, decltype(&MappingProbe::get)>);
static_assert(!AcceptsField<RecordBinding<MappingProbe>, decltype(&MappingProbe::get),
                            decltype(&MappingProbe::set)>);
static_assert(
    !AcceptsField<RecordBinding<MappingProbe>, decltype(&MappingProbe::value), converter<int>>);
static_assert(
    !AcceptsField<RecordBinding<MappingProbe>, decltype(&MappingProbe::value), std::size_t>);

struct MoleculeFrame
{
    virtual ~MoleculeFrame() = default;
    virtual std::string_view kind() const = 0;
};

struct ThreeAtomFrame : MoleculeFrame
{
    std::array<int, 3> atoms;
    ThreeAtomFrame(int i, int j, int k) : atoms{i, j, k} {}
    std::string_view kind() const override
    {
        return "three_atom";
    }
};

struct WaterFrame : MoleculeFrame
{
    int oxygen;
    explicit WaterFrame(int index) : oxygen(index) {}
    std::string_view kind() const override
    {
        return "water_frame";
    }
};

auto three_atom_binding()
{
    return bind<ThreeAtomFrame>()
        .field(Field::Int("i").min(0), element(&ThreeAtomFrame::atoms, 0))
        .field(Field::Int("j").min(0), element(&ThreeAtomFrame::atoms, 1))
        .field(Field::Int("k").min(0), element(&ThreeAtomFrame::atoms, 2))
        .construct(
            [](const Config& config)
            {
                return ThreeAtomFrame{config.get<int>("i"), config.get<int>("j"),
                                      config.get<int>("k")};
            });
}

auto frame_binding()
{
    return tagged<std::unique_ptr<MoleculeFrame>>("kind")
        .add_case("three_atom", three_atom_binding())
        .add_case("water_frame", bind<WaterFrame>()
                                     .field(Field::Int("oxygen").min(0), &WaterFrame::oxygen)
                                     .construct([](const Config& config)
                                                { return WaterFrame{config.get<int>("oxygen")}; }));
}

class Distance
{
   public:
    explicit Distance(double value) : value_(value) {}
    double value() const
    {
        return value_;
    }
    static Schema schema()
    {
        return {Field::Float("value").min(0.0)};
    }
    static Distance from_config(const Config& config)
    {
        return Distance{config.get<double>("value")};
    }
    Config to_config() const
    {
        return Config(make_table({{"value", value_}}), schema());
    }

   private:
    double value_;
};

// No tiny_schema methods, no public storage, and no default constructor.
class Position
{
   public:
    Position(double x, double y) : x_(x), y_(y) {}
    double x() const
    {
        return x_;
    }
    double y() const
    {
        return y_;
    }

   private:
    double x_;
    double y_;
};

auto position_binding()
{
    return bind<Position>()
        .field(Field::Float("x").min(0.0), tiny_schema::property(&Position::x))
        .field(Field::Float("y").min(0.0), tiny_schema::property(&Position::y))
        .construct([](const Config& config)
                   { return Position{config.get<double>("x"), config.get<double>("y")}; });
}
}  // namespace

TEST_CASE("record binding generates a constrained payload schema")
{
    const auto schema = three_atom_binding().schema();
    REQUIRE(schema.fields.size() == 3);
    CHECK(schema.fields[0].m_name == "i");
    CHECK(schema.fields[1].m_name == "j");
    CHECK(schema.fields[2].m_name == "k");
    CHECK_FALSE(schema.tagged.has_value());
    CHECK_FALSE(schema.known_names().contains("kind"));
    CHECK_NOTHROW(schema.validate());
    CHECK_THROWS_AS(Config(make_table({{"i", -1}, {"j", 2}, {"k", 3}}), schema), Error);
}

TEST_CASE("record binding round trips a non-default-constructible value")
{
    const auto binding = three_atom_binding();
    const auto config = binding.to_config(ThreeAtomFrame{1, 2, 3});
    CHECK(config.get<int>("i") == 1);
    CHECK(config.get<int>("j") == 2);
    CHECK(config.get<int>("k") == 3);
    const auto restored = binding.from_config(config);
    CHECK(restored.atoms == std::array<int, 3>{1, 2, 3});
    CHECK_THROWS_AS(binding.to_config(ThreeAtomFrame{-1, 2, 3}), Error);

    // Bindings own their mappings and survive copies.
    const auto copy = binding;
    CHECK(copy.from_config(config).atoms == restored.atoms);
    const auto invalid_index =
        bind<ThreeAtomFrame>().field(Field::Int("i"), element(&ThreeAtomFrame::atoms, 3));
    CHECK_THROWS_AS(invalid_index.to_config(restored), Error);
}

TEST_CASE("writable fields infer loading without constructor argument order")
{
    struct Frame
    {
        std::string label;
        std::array<int, 3> atoms{};
    };
    const auto binding = bind<Frame>()
                             .field(Field::Int("k").min(0), element(&Frame::atoms, 2))
                             .field(Field::String("label"), &Frame::label)
                             .field(Field::Int("i").min(0), element(&Frame::atoms, 0))
                             .field(Field::Int("j").min(0), element(&Frame::atoms, 1));
    const auto config = binding.to_config(Frame{"sample", {4, 5, 6}});
    const auto copy = binding;
    const auto restored = copy.from_config(config);
    CHECK(restored.label == "sample");
    CHECK(restored.atoms == std::array<int, 3>{4, 5, 6});

    const auto reordered = bind<Frame>()
                               .field(Field::Int("j").min(0), element(&Frame::atoms, 1))
                               .field(Field::Int("i").min(0), element(&Frame::atoms, 0))
                               .field(Field::String("label"), &Frame::label)
                               .field(Field::Int("k").min(0), element(&Frame::atoms, 2));
    CHECK(reordered.from_config(config).atoms == restored.atoms);
    CHECK(reordered.from_config(config).label == restored.label);

    const auto read_only =
        bind<Frame>().field(Field::String("label"),
                            tiny_schema::property([](const Frame& frame) { return frame.label; }));
    CHECK_THROWS_AS(read_only.from_config(read_only.to_config(restored)), Error);
    const auto non_default = bind<WaterFrame>().field(Field::Int("oxygen"), &WaterFrame::oxygen);
    CHECK_THROWS_AS(non_default.from_config(non_default.to_config(WaterFrame{7})), Error);
    const auto invalid_index = bind<Frame>().field(Field::Int("i"), element(&Frame::atoms, 3));
    CHECK_THROWS_AS(
        invalid_index.from_config(Config(make_table({{"i", 1}}), invalid_index.schema())), Error);
}

TEST_CASE("explicit field setters load properties through member functions or lambdas")
{
    class Settings
    {
       public:
        int count() const
        {
            return count_;
        }
        void set_count(int count)
        {
            count_ = count;
        }
        std::string label;

       private:
        int count_ = 0;
    };
    const auto binding =
        bind<Settings>()
            .field(Field::String("label"),
                   tiny_schema::property([](const Settings& value) { return value.label; },
                                         [](Settings& value, std::string label)
                                         { value.label = std::move(label); }))
            .field(Field::Int("count").min(1),
                   tiny_schema::property(&Settings::count, &Settings::set_count));
    const auto copy = binding;
    const auto config = Config(make_table({{"count", 7}, {"label", "example"}}), binding.schema());
    const auto value = copy.from_config(config);
    CHECK(value.count() == 7);
    CHECK(value.label == "example");
    const auto saved = binding.to_config(value);
    CHECK(saved.get<int>("count") == 7);
    CHECK(saved.get<std::string>("label") == "example");

    const Config invalid(make_table({{"count", 0}, {"label", "example"}}),
                         Schema{Field::Int("count"), Field::String("label")});
    CHECK_THROWS_AS(binding.from_config(invalid), Error);
}

TEST_CASE("bindings convert domain members and properties with existing conversion methods")
{
    struct Measurement
    {
        Distance distance{0.0};
        Distance uncertainty{0.0};
    };
    static_assert(!std::default_initializable<Distance>);
    const auto binding =
        bind<Measurement>()
            .field(Field::Table("distance", Distance::schema()), &Measurement::distance)
            .field(Field::Table("uncertainty", Distance::schema()),
                   tiny_schema::property([](const Measurement& value) -> const Distance&
                                         { return value.uncertainty; },
                                         [](Measurement& value, Distance uncertainty)
                                         { value.uncertainty = uncertainty; }));
    const auto saved = binding.to_config(Measurement{Distance{2.5}, Distance{0.1}});
    const auto restored = binding.from_config(saved);
    CHECK(restored.distance.value() == 2.5);
    CHECK(restored.uncertainty.value() == 0.1);
    CHECK(saved.get<Config>("distance").get<double>("value") == 2.5);

    const Config invalid(
        make_table({{"distance", make_table({{"value", -1.0}})}, {"uncertainty", Distance{0.1}}}),
        Schema{Field::Table("distance", {Field::Float("value")}),
               Field::Table("uncertainty", Distance::schema())});
    CHECK_THROWS_AS(binding.from_config(invalid), Error);
    CHECK_THROWS_AS(binding.to_config(Measurement{Distance{-1.0}, Distance{0.1}}), Error);

    // A domain wrapper can also be represented as a scalar through an explicit property.
    const auto scalar = bind<Measurement>().field(
        Field::Float("distance").min(0.0),
        tiny_schema::property([](const Measurement& value) { return value.distance.value(); },
                              [](Measurement& value, double distance)
                              { value.distance = Distance{distance}; }));
    const auto scalar_config = scalar.to_config(Measurement{Distance{3.5}, Distance{0.0}});
    CHECK(scalar_config.get<double>("distance") == 3.5);
    CHECK(scalar.from_config(scalar_config).distance.value() == 3.5);
}

TEST_CASE("explicit child bindings convert domain members and properties without model hooks")
{
    class Particle
    {
       public:
        Position origin{0.0, 0.0};
        const Position& position() const
        {
            return position_;
        }
        void set_position(Position position)
        {
            position_ = std::move(position);
        }

       private:
        Position position_{0.0, 0.0};
    };
    static_assert(!std::default_initializable<Position>);
    static_assert(!tiny_schema::detail::ConstructibleFromConfig<Position>);
    static_assert(!tiny_schema::detail::ConvertibleToConfig<Position>);
    // Return and copy bindings to exercise ownership of temporary child mappings.
    const auto binding = []
    {
        const auto position = position_binding();
        return bind<Particle>()
            .field(Field::Table("origin", position.schema()),
                   member(&Particle::origin).convert_with(position))
            .field(Field::Table("position", position.schema()),
                   tiny_schema::property(&Particle::position, &Particle::set_position)
                       .convert_with(position));
    }();
    const auto copy = binding;
    Particle particle;
    particle.origin = Position{1.0, 2.0};
    particle.set_position(Position{3.0, 4.0});
    const auto saved = copy.to_config(particle);
    CHECK(saved.get<Config>("origin").get<double>("x") == 1.0);
    CHECK(saved.get<Config>("position").get<double>("y") == 4.0);
    const auto restored = binding.from_config(saved);
    CHECK(restored.origin.x() == 1.0);
    CHECK(restored.origin.y() == 2.0);
    CHECK(restored.position().x() == 3.0);
    CHECK(restored.position().y() == 4.0);

    const Config invalid(make_table({{"origin", make_table({{"x", -1.0}, {"y", 2.0}})},
                                     {"position", saved.get<Config>("position")}}),
                         Schema{Field::Table("origin", {Field::Float("x"), Field::Float("y")}),
                                Field::Table("position", position_binding().schema())});
    CHECK_THROWS_AS(binding.from_config(invalid), Error);
    particle.set_position(Position{-1.0, 4.0});
    CHECK_THROWS_AS(binding.to_config(particle), Error);
}

TEST_CASE("record binding validators check normalized values before construction and on saving")
{
    struct Interval
    {
        int begin = 0;
        int end = 0;
    };
    int checks = 0;
    const auto binding = bind<Interval>()
                             .add_validator(
                                 [&](const Config& config)
                                 {
                                     ++checks;
                                     if (config.get<int>("begin") >= config.get<int>("end"))
                                         throw Error("begin must precede end");
                                 })
                             .field(Field::Int("begin"), &Interval::begin)
                             .field(Field::Int("end").default_value(5), &Interval::end)
                             .add_validator(
                                 [](const Config& config)
                                 {
                                     if (config.get<int>("end") > 10)
                                         throw Error("end exceeds limit");
                                 });
    REQUIRE(binding.schema().validators.size() == 2);
    const Config input(make_table({{"begin", 2}}), Schema{Field::Int("begin")});
    const auto loaded = binding.from_config(input);
    CHECK(loaded.end == 5);
    CHECK(checks == 1);
    CHECK(binding.to_config(loaded).get<int>("end") == 5);
    CHECK(checks == 2);
    CHECK_THROWS_AS(binding.to_config(Interval{5, 5}), Error);
    CHECK_THROWS_AS(binding.to_config(Interval{2, 11}), Error);
    CHECK_THROWS_AS(Config(make_table({{"begin", 6}}), binding.schema()), Error);

    int constructions = 0;
    auto custom = binding;
    custom.construct(
        [&](const Config& config)
        {
            ++constructions;
            return Interval{config.get<int>("begin"), config.get<int>("end")};
        });
    const Config invalid(make_table({{"begin", 6}}), Schema{Field::Int("begin")});
    try
    {
        custom.from_config(invalid);
        FAIL("Expected validator failure");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error).find("begin must precede end") != std::string::npos);
    }
    CHECK(constructions == 0);
    CHECK(custom.from_config(input).end == 5);
    CHECK(constructions == 1);
    CHECK_THROWS_AS(custom.add_validator({}), Error);
    CHECK(custom.schema().validators.size() == 2);
}

TEST_CASE("tagged binding validators see normalized cases and run on both conversion directions")
{
    int payload_checks = 0;
    int tagged_checks = 0;
    int constructions = 0;
    auto water = bind<WaterFrame>()
                     .field(Field::Int("oxygen").default_value(4), &WaterFrame::oxygen)
                     .add_validator([&](const Config&) { ++payload_checks; })
                     .construct(
                         [&](const Config& config)
                         {
                             ++constructions;
                             CHECK_FALSE(config.contains("kind"));
                             return WaterFrame{config.get<int>("oxygen")};
                         });
    auto binding = tagged<std::unique_ptr<MoleculeFrame>>("kind")
                       .add_validator(
                           [&](const Config& config)
                           {
                               if (config.get<std::string>("kind") == "water_frame")
                               {
                                   CHECK(payload_checks == ++tagged_checks);
                                   if (config.get<int>("oxygen") > 5)
                                       throw Error("oxygen exceeds limit");
                               }
                           })
                       .add_case("water_frame", water)
                       .add_case("three_atom", three_atom_binding());
    REQUIRE(binding.schema().validators.size() == 1);
    const Config input(make_table({{"kind", "water_frame"}}), Schema{Field::String("kind")});
    const auto loaded = binding.from_config(input);
    CHECK(dynamic_cast<const WaterFrame&>(*loaded).oxygen == 4);
    CHECK(payload_checks == 1);
    CHECK(tagged_checks == 1);
    CHECK(constructions == 1);
    CHECK(binding.to_config(loaded).get<int>("oxygen") == 4);
    CHECK(payload_checks == 2);
    CHECK(tagged_checks == 2);
    CHECK(
        binding.from_config(binding.to_config(std::make_unique<ThreeAtomFrame>(1, 2, 3)))->kind() ==
        "three_atom");
    const Config invalid(make_table({{"kind", "water_frame"}, {"oxygen", 6}}),
                         Schema{Field::String("kind"), Field::Int("oxygen")});
    const auto copy = binding;
    CHECK_THROWS_AS(copy.from_config(invalid), Error);
    CHECK(constructions == 1);
    CHECK_THROWS_AS(copy.to_config(std::make_unique<WaterFrame>(6)), Error);
    CHECK_THROWS_AS(Config(invalid.values(), copy.schema()), Error);
    CHECK_THROWS_AS(binding.add_validator({}), Error);
    CHECK(binding.schema().validators.size() == 1);
}

TEST_CASE("tagged binding dispatches and serializes multiple payload cases")
{
    const auto binding = frame_binding();
    const auto schema = binding.schema();
    REQUIRE(schema.tagged.has_value());
    CHECK(schema.tagged->discriminator == "kind");
    CHECK(schema.tagged->alternatives.size() == 2);
    const auto three = binding.from_config(
        Config(make_table({{"kind", "three_atom"}, {"i", 4}, {"j", 5}, {"k", 6}}), schema));
    REQUIRE(dynamic_cast<const ThreeAtomFrame*>(three.get()) != nullptr);
    CHECK(static_cast<const ThreeAtomFrame&>(*three).atoms == std::array<int, 3>{4, 5, 6});
    const auto three_config = binding.to_config(three);
    CHECK(three_config.get<std::string>("kind") == "three_atom");
    CHECK(three_config.get<int>("k") == 6);
    const auto water =
        binding.from_config(Config(make_table({{"kind", "water_frame"}, {"oxygen", 7}}), schema));
    REQUIRE(dynamic_cast<const WaterFrame*>(water.get()) != nullptr);
    CHECK(static_cast<const WaterFrame&>(*water).oxygen == 7);
    const auto water_config = binding.to_config(water);
    CHECK(water_config.get<std::string>("kind") == "water_frame");
    CHECK(water_config.get<int>("oxygen") == 7);
    CHECK_FALSE(three_atom_binding().to_config(ThreeAtomFrame{1, 2, 3}).contains("kind"));
    CHECK_THROWS_AS(
        tagged<std::unique_ptr<MoleculeFrame>>("i").add_case("three_atom", three_atom_binding()),
        Error);
}

TEST_CASE("tagged bindings convert nested polymorphic fields through the shared interface")
{
    struct Scene
    {
        std::vector<std::unique_ptr<MoleculeFrame>> frames;
    };
    const auto frames = frame_binding();
    const auto scene = bind<Scene>().field(Field::Table("frames", frames.schema()).array(),
                                           member(&Scene::frames).convert_with(frames));
    Scene original;
    original.frames.push_back(std::make_unique<ThreeAtomFrame>(1, 2, 3));
    original.frames.push_back(std::make_unique<WaterFrame>(4));
    const auto config = scene.to_config(original);
    const auto restored = scene.from_config(config);
    REQUIRE(restored.frames.size() == 2);
    CHECK(dynamic_cast<const ThreeAtomFrame&>(*restored.frames[0]).atoms[2] == 3);
    CHECK(dynamic_cast<const WaterFrame&>(*restored.frames[1]).oxygen == 4);
    CHECK(config.get<decltype(Scene::frames)>("frames", frames)[1]->kind() == "water_frame");
    CHECK_THROWS_AS(frames.write(std::unique_ptr<MoleculeFrame>{}), Error);
}

TEST_CASE("tagged binding rejects unknown tags")
{
    const auto binding = frame_binding();
    const auto raw = make_table({{"kind", "unknown"}});
    CHECK_THROWS_AS(Config(raw, binding.schema()), Error);
    CHECK_THROWS_AS(binding.from_config(Config(raw, Schema{Field::String("kind")})), Error);
    struct UnknownFrame : MoleculeFrame
    {
        std::string_view kind() const override
        {
            return "unknown";
        }
    };
    CHECK_THROWS_AS(binding.to_config(std::make_unique<UnknownFrame>()), Error);
}

TEST_CASE("bindings load dynamic fixed and nested arrays through members and setters")
{
    struct Arrays
    {
        std::vector<int> dynamic;
        std::array<int, 3> fixed{};
        std::vector<std::array<int, 2>> pairs;
        std::vector<bool> flags;
        std::array<int, 0> empty;
    };
    const auto binding =
        bind<Arrays>()
            .field(Field::Int("dynamic").min(0).array(),
                   tiny_schema::property([](const Arrays& value) -> const std::vector<int>&
                                         { return value.dynamic; },
                                         [](Arrays& value, std::vector<int> items)
                                         { value.dynamic = std::move(items); }))
            // Deliberately omit the schema extent to exercise the C++ fixed-size check.
            .field(Field::Int("fixed").array(), &Arrays::fixed)
            .field(Field::Int("pairs").array(2).array(), &Arrays::pairs)
            .field(Field::Bool("flags").array(), &Arrays::flags)
            .field(Field::Int("empty").array(0), &Arrays::empty);
    const Arrays input{{1, 2}, {3, 4, 5}, {{6, 7}, {8, 9}}, {true, false}, {}};
    const auto config = binding.to_config(input);
    const auto restored = binding.from_config(config);
    CHECK(restored.dynamic == input.dynamic);
    CHECK(restored.fixed == input.fixed);
    CHECK(restored.pairs == input.pairs);
    CHECK(restored.flags == input.flags);
    CHECK(restored.empty.empty());
    CHECK(binding.from_config(binding.to_config(Arrays{})).dynamic.empty());
    for (const auto& wrong : {std::vector<int>{1, 2}, std::vector<int>{1, 2, 3, 4}})
        CHECK_THROWS_AS(
            binding.from_config(config.with_values({{"fixed", wrong}}, binding.schema())), Error);
    const std::vector<std::int64_t> overflow{std::int64_t{std::numeric_limits<int>::max()} + 1};
    CHECK_THROWS_AS(
        binding.from_config(config.with_values({{"dynamic", overflow}}, binding.schema())), Error);
}

TEST_CASE("bindings load tensors through members and setters with shape validation")
{
    struct Grid
    {
        Tensor<double, 2> matrix{{0, 0}, {}};
    };
    const auto binding =
        bind<Grid>().field(Field::Float("matrix").tensor({Extent::Dynamic, 2}), &Grid::matrix);
    const auto property = bind<Grid>().field(
        Field::Float("matrix").tensor({Extent::Dynamic, 2}),
        tiny_schema::property([](const Grid& value) -> const Tensor<double, 2>&
                              { return value.matrix; }, [](Grid& value, Tensor<double, 2> matrix)
                              { value.matrix = std::move(matrix); }));
    const Grid input{Tensor<double, 2>{{2, 2}, {1.0, 2.0, 3.0, 4.0}}};
    const auto saved = binding.to_config(input);
    const auto restored = binding.from_config(saved);
    CHECK(restored.matrix.shape() == input.matrix.shape());
    CHECK(restored.matrix.data() == input.matrix.data());
    CHECK(property.from_config(property.to_config(input)).matrix.data() == input.matrix.data());
    CHECK_THROWS_AS(binding.to_config(Grid{Tensor<double, 2>{{1, 3}, {1.0, 2.0, 3.0}}}), Error);
    CHECK_THROWS_AS(binding.to_config(Grid{Tensor<double, 2>{{2, 2}, {1.0}}}), Error);
    const Config ragged(
        make_table({{"matrix", std::vector<std::vector<double>>{{1.0, 2.0}, {3.0}}}}),
        Schema{Field::Float("matrix").array().array()});
    CHECK_THROWS_AS(binding.from_config(ragged), Error);
    // The target Tensor rank is checked even when the schema allows a different rank.
    const auto wrong_rank = bind<Grid>().field(Field::Float("matrix").array(), &Grid::matrix);
    const Config flat(make_table({{"matrix", std::vector<double>{1.0, 2.0}}}), wrong_rank.schema());
    CHECK_THROWS_AS(wrong_rank.from_config(flat), Error);

    struct Names
    {
        Tensor<std::string, 1> labels{{0}, {}};
    };
    const auto names =
        bind<Names>().field(Field::String("labels").tensor({Extent::Dynamic}), &Names::labels);
    const Names input_names{Tensor<std::string, 1>{{2}, {"first", "second"}}};
    CHECK(names.from_config(names.to_config(input_names)).labels.data() ==
          input_names.labels.data());
}

TEST_CASE("bindings load maps and raw table fields including normalized defaults")
{
    const Schema settings{Field::Bool("enabled").default_value(true)};
    struct Tables
    {
        std::map<std::string, double> weights;
        std::unordered_map<std::string, std::vector<int>> groups;
        TableValue metadata;
        Config settings{make_table({}), Schema{}};
    };
    const auto binding =
        bind<Tables>()
            .field(Field::Map("weights", Field::Float(no_name).min(0.0)),
                   tiny_schema::property(
                       [](const Tables& value) -> const std::map<std::string, double>&
                       { return value.weights; },
                       [](Tables& value, std::map<std::string, double> weights)
                       { value.weights = std::move(weights); }))
            .field(Field::Map("groups", Field::Int(no_name).array()), &Tables::groups)
            .field(Field::Table("metadata",
                                {Field::String("name"), Field::Int("version").default_value(1)}),
                   &Tables::metadata)
            .field(Field::Table("settings", settings), &Tables::settings);
    const auto config = Config(
        make_table({{"weights", std::map<std::string, double>{{"first", 0.5}}},
                    {"groups", std::unordered_map<std::string, std::vector<int>>{{"a", {1, 2}},
                                                                                 {"empty", {}}}},
                    {"metadata", make_table({{"name", "example"}})},
                    {"settings", make_table({})}}),
        binding.schema());
    const auto restored = binding.from_config(config);
    CHECK(restored.weights.at("first") == 0.5);
    CHECK(restored.groups.at("a") == std::vector<int>{1, 2});
    CHECK(restored.groups.at("empty").empty());
    CHECK(read_value<int>(restored.metadata.at("version"), "version") == 1);
    CHECK(restored.settings.get<bool>("enabled"));
    const auto saved = binding.to_config(restored);
    CHECK(saved.get<Config>("metadata").get<std::string>("name") == "example");
    CHECK(binding.from_config(saved).weights == restored.weights);
    CHECK(binding.from_config(saved).groups == restored.groups);
    auto empty = restored;
    empty.weights.clear();
    empty.groups.clear();
    CHECK(binding.from_config(binding.to_config(empty)).weights.empty());
    CHECK(binding.from_config(binding.to_config(empty)).groups.empty());
    empty.weights.emplace("bad", -1.0);
    CHECK_THROWS_AS(binding.to_config(empty), Error);
}

TEST_CASE("bindings recursively convert domain arrays and maps with methods or child bindings")
{
    struct Domains
    {
        std::vector<Distance> distances;
        std::map<std::string, Distance> distances_by_name;
        std::array<Position, 2> anchors{Position{0.0, 0.0}, Position{0.0, 0.0}};
        std::vector<Position> positions;
        std::unordered_map<std::string, std::vector<Position>> groups;
    };
    const auto position = position_binding();
    const auto binding =
        bind<Domains>()
            .field(Field::Table("distances", Distance::schema()).array(), &Domains::distances)
            .field(Field::Map("distances_by_name", Distance::schema()), &Domains::distances_by_name)
            .field(Field::Table("anchors", position.schema()).array(2),
                   member(&Domains::anchors).convert_with(position))
            .field(Field::Table("positions", position.schema()).array(),
                   tiny_schema::property([](const Domains& value) -> const std::vector<Position>&
                                         { return value.positions; },
                                         [](Domains& value, std::vector<Position> positions)
                                         { value.positions = std::move(positions); })
                       .convert_with(position))
            .field(Field::Map("groups", Type::array(Type::table(position.schema()))),
                   member(&Domains::groups).convert_with(position));
    const Domains input{{Distance{1.5}, Distance{2.5}},
                        {{"a", Distance{3.5}}},
                        {Position{1.0, 2.0}, Position{3.0, 4.0}},
                        {Position{5.0, 6.0}},
                        {{"a", {Position{7.0, 8.0}}}, {"empty", {}}}};
    const auto copy = binding;
    const auto config = copy.to_config(input);
    const auto restored = binding.from_config(config);
    REQUIRE(restored.distances.size() == 2);
    CHECK(restored.distances[1].value() == 2.5);
    CHECK(restored.distances_by_name.at("a").value() == 3.5);
    CHECK(restored.anchors[0].x() == 1.0);
    CHECK(restored.anchors[1].y() == 4.0);
    REQUIRE(restored.positions.size() == 1);
    CHECK(restored.positions[0].x() == 5.0);
    CHECK(restored.groups.at("a")[0].y() == 8.0);
    CHECK(restored.groups.at("empty").empty());
    const auto empty = binding.from_config(binding.to_config(Domains{}));
    CHECK(empty.distances.empty());
    CHECK(empty.distances_by_name.empty());
    CHECK(empty.positions.empty());
    CHECK(empty.groups.empty());
    auto invalid = input;
    invalid.groups.at("a")[0] = Position{-1.0, 8.0};
    CHECK_THROWS_AS(binding.to_config(invalid), Error);
}

TEST_CASE("tagged bindings retain case schemas without exposing their field declarations")
{
    auto binding = frame_binding();
    auto exported = binding.schema();
    exported.tagged->alternatives.at("water_frame")->fields.clear();
    exported.tagged->alternatives.erase("three_atom");
    const auto saved = binding.to_config(std::make_unique<WaterFrame>(4));
    CHECK(saved.get<int>("oxygen") == 4);
    CHECK_THROWS_AS(binding.to_config(std::make_unique<WaterFrame>(-1)), Error);
    CHECK(binding.schema().tagged->alternatives.size() == 2);
    CHECK(binding.to_config(std::make_unique<ThreeAtomFrame>(1, 2, 3)).get<int>("k") == 3);

    struct CountCopies
    {
        int* copies;
        explicit CountCopies(int& count) : copies(&count) {}
        CountCopies(const CountCopies& other) : copies(other.copies)
        {
            ++*copies;
        }
        void operator()(const Config&) const {}
    };
    int validator_copies = 0;
    binding.add_validator(CountCopies{validator_copies});
    validator_copies = 0;
    CHECK(binding.to_config(std::make_unique<WaterFrame>(2)).get<int>("oxygen") == 2);
    CHECK(validator_copies == 0);

    int checks = 0;
    binding.add_validator([&](const Config&) { ++checks; });
    const Value raw{make_table({{"kind", "water_frame"}, {"oxygen", 2}})};
    const auto frame = binding.read(ValueView(raw));
    CHECK(checks == 1);
    CHECK(ValueView(raw).as_table()["kind"].as<std::string>() == "water_frame");
    const auto encoded = binding.write(frame);
    CHECK(checks == 2);
    CHECK(ValueView(encoded).as_table()["oxygen"].as<int>() == 2);
    CHECK_THROWS_AS(binding.add_case("water_frame", three_atom_binding()), Error);
    CHECK(binding.to_config(std::make_unique<WaterFrame>(2)).get<int>("oxygen") == 2);
}

TEST_CASE("nested binding conversion enforces both field and converter constraints")
{
    struct Child
    {
        int value;
    };
    struct Parent
    {
        Child child;
    };
    const auto child = bind<Child>().field(Field::Int("value").min(2), &Child::value);
    const auto parent =
        bind<Parent>().field(Field::Table("child", Schema{Field::Int("value").max(8)}),
                             member(&Parent::child).convert_with(child));
    for (int bad : {1, 9})
    {
        const Value raw{make_table({{"child", make_table({{"value", bad}})}})};
        CHECK_THROWS_AS(parent.read(ValueView(raw)), Error);
        CHECK_THROWS_AS(parent.write(Parent{Child{bad}}), Error);
    }
    const Value raw{make_table({{"child", make_table({{"value", 4}})}})};
    CHECK(parent.read(ValueView(raw)).child.value == 4);
    CHECK(ValueView(raw).as_table()["child"].as_table()["value"].as<int>() == 4);
}

TEST_CASE("named mappings own their policies and compose modifiers in either order")
{
    struct Amount
    {
        int value = 0;
    };
    struct Settings
    {
        Amount amount;
    };
    const auto conversion =
        make_converter<Amount>([](ValueView view) { return Amount{view.as<int>()}; },
                               [](const Amount& value) { return to_value(value.value); });
    const auto original = member(&Settings::amount).convert_with(conversion);
    const auto reader = [calls = 0](TableView input) mutable
    { return Amount{input["offset"].as<int>() + ++calls}; };
    const auto first = original.load_from(reader);
    const auto second = member(&Settings::amount).load_from(reader).convert_with(conversion);
    auto make_binding = [](auto mapping)
    {
        return bind<Settings>()
            .field(Field::Int("offset").default_value(10))
            .field(Field::Int("amount").optional(), mapping);
    };
    const auto a = make_binding(first);
    const auto b = make_binding(second);
    const Config input({}, a.schema());
    CHECK(a.from_config(input).amount.value == 11);
    const auto copy = a;
    CHECK(a.from_config(input).amount.value == 12);
    CHECK(copy.from_config(input).amount.value == 12);
    CHECK(b.from_config(input).amount.value == 11);
    CHECK(a.to_config(Settings{Amount{7}}).get<int>("amount") == 7);
    CHECK(a.from_config(input).amount.value == 13);  // Writing does not call the reader.

    const auto ordinary = make_binding(original);
    CHECK(ordinary.from_config(input).amount.value == 0);
    CHECK(
        ordinary.from_config(input.with_values({{"amount", 4}}, ordinary.schema())).amount.value ==
        4);
    const auto replaced = make_binding(first.load_from([](TableView) { return Amount{99}; }));
    CHECK(replaced.from_config(input).amount.value == 99);
    CHECK(replaced.to_config(Settings{Amount{7}}).get<int>("amount") == 7);
    struct Writer
    {
        Value write(const Amount& value) const
        {
            return to_value(value.value * 2);
        }
    };
    const auto changed_writer = make_binding(first.convert_with(Writer{}));
    CHECK(changed_writer.from_config(input).amount.value == 11);
    CHECK(changed_writer.to_config(Settings{Amount{7}}).get<int>("amount") == 14);
}

TEST_CASE("property and element mappings compose conversion and config-aware loading")
{
    struct Amount
    {
        int value = 0;
    };
    struct Settings
    {
        Amount stored;
        Amount fixed[2]{};
        std::vector<Amount> dynamic = std::vector<Amount>(1);
        Amount get() const
        {
            return stored;
        }
        void set(Amount value)
        {
            stored = value;
        }
    };
    const auto conversion =
        make_converter<Amount>([](ValueView view) { return Amount{view.as<int>()}; },
                               [](const Amount& value) { return to_value(value.value); });
    const auto binding =
        bind<Settings>()
            .field(Field::Int("input").default_value(6))
            .field(Field::Int("property").optional(),
                   property(&Settings::get, &Settings::set)
                       .convert_with(conversion)
                       .load_from([](TableView input) { return Amount{input["input"].as<int>()}; }))
            .field(
                Field::Int("fixed").optional(),
                element(&Settings::fixed, 1)
                    .load_from([](TableView input) { return Amount{input["input"].as<int>() + 1}; })
                    .convert_with(conversion))
            .field(Field::Int("dynamic").default_value(8),
                   element(&Settings::dynamic, 0).convert_with(conversion));
    const auto loaded = binding.from_config(Config({}, binding.schema()));
    CHECK(loaded.stored.value == 6);
    CHECK(loaded.fixed[0].value == 0);
    CHECK(loaded.fixed[1].value == 7);
    REQUIRE(loaded.dynamic.size() == 1);
    CHECK(loaded.dynamic[0].value == 8);
    const auto saved = binding.to_config(loaded);
    CHECK(saved.get<int>("property") == 6);
    CHECK(saved.get<int>("fixed") == 7);
    CHECK(saved.get<int>("dynamic") == 8);
    auto too_small = loaded;
    too_small.dynamic.clear();
    CHECK_THROWS_AS(binding.to_config(too_small), Error);
    const auto out_of_bounds = bind<Settings>().field(
        Field::Int("missing").optional(), element(&Settings::dynamic, 1)
                                              .convert_with(conversion)
                                              .load_from([](TableView) { return Amount{1}; }));
    CHECK_THROWS_AS(out_of_bounds.from_config(Config({}, out_of_bounds.schema())), Error);
}

TEST_CASE("getter-only properties and const members support explicit writing policies")
{
    struct Immutable
    {
        const int value;
        const int& get() const
        {
            return value;
        }
    };
    struct Writer
    {
        Value write(int value) const
        {
            return to_value(value);
        }
    };
    const auto binding =
        bind<Immutable>()
            .field(Field::Int("value"), member(&Immutable::value).convert_with(Writer{}))
            .field(Field::Int("property"), property(&Immutable::get).convert_with(Writer{}))
            .construct([](const Config& config) { return Immutable{config.get<int>("value")}; });
    const auto saved = binding.to_config(Immutable{9});
    CHECK(saved.get<int>("property") == 9);
    CHECK(binding.from_config(saved).value == 9);

    struct Mutable
    {
        int value = 0;
    };
    const auto readonly = bind<Mutable>().field(
        Field::Int("value"),
        property([](const Mutable& value) -> const int& { return value.value; }));
    CHECK_THROWS_AS(readonly.from_config(readonly.to_config(Mutable{3})), Error);
}
