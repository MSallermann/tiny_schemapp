#include <doctest/doctest.h>
#include <tiny_schema++/schema.hpp>

#include <optional>

namespace application
{
// Application-owned storage, with no schema/conversion methods and no STL containers.
class AtomList
{
   public:
    void append(int atom)
    {
        if (count_ == 4)
            throw std::length_error("Too many atoms");
        atoms_[count_++] = atom;
    }
    int size() const
    {
        return count_;
    }
    int at(int index) const
    {
        return atoms_[index];
    }

   private:
    int atoms_[4]{};
    int count_ = 0;
};

struct Point
{
    double x = 0.0;
    double y = 0.0;
};
}  // namespace application

namespace tiny_schema
{
template <>
struct converter<application::AtomList>
{
    application::AtomList read(ValueView view) const
    {
        application::AtomList atoms;
        for (auto item : view.as_array()) atoms.append(item.as<int>());
        return atoms;
    }
    Value write(const application::AtomList& atoms) const
    {
        return make_array(atoms.size(),
                          [&](std::size_t i) { return atoms.at(static_cast<int>(i)); });
    }
};

template <>
struct converter<application::Point>
{
    application::Point read(ValueView view) const
    {
        auto coordinates = view.as_array();
        if (coordinates.size() != 2)
            throw Error("A point needs two coordinates");
        return {coordinates[0].as<double>(), coordinates[1].as<double>()};
    }
    Value write(const application::Point& point) const
    {
        return make_array(2, [&](std::size_t i) { return i == 0 ? point.x : point.y; });
    }
};
}  // namespace tiny_schema

using namespace tiny_schema;

TEST_CASE("Map conversion rejects keys made equivalent by application policies")
{
    // Length-based policies are valid but merge different spellings. Conversion must diagnose
    // those collisions while still accepting keys that remain distinct under the same policies.
    struct ByLength
    {
        bool operator()(const std::string& a, const std::string& b) const
        {
            return a.size() < b.size();
        }
    };
    struct HashLength
    {
        std::size_t operator()(const std::string& a) const
        {
            return a.size();
        }
    };
    struct EqualLength
    {
        bool operator()(const std::string& a, const std::string& b) const
        {
            return a.size() == b.size();
        }
    };
    using Ordered = std::map<std::string, int, ByLength>;
    using Unordered = std::unordered_map<std::string, int, HashLength, EqualLength>;
    const auto value = make_table_value({{"one", 1}, {"two", 2}});
    CHECK_THROWS_WITH_AS(ValueView(value).as<Ordered>(), doctest::Contains("key collides"), Error);
    CHECK_THROWS_WITH_AS(ValueView(value).as<Unordered>(), doctest::Contains("key collides"),
                         Error);
    const auto distinct = make_table_value({{"a", 1}, {"bb", 2}});
    CHECK(ValueView(distinct).as<Ordered>().size() == 2);
    CHECK(ValueView(distinct).as<Unordered>().size() == 2);
}
using application::AtomList;
using application::Point;

TEST_CASE("Optional values use explicit null and compose with bindings")
{
    const auto empty = to_value(std::optional<int>{});
    CHECK(empty.holds<Null>());
    CHECK_FALSE(ValueView(empty).as<std::optional<int>>().has_value());

    const auto present = to_value(std::optional<int>{7});
    CHECK(ValueView(present).as<std::optional<int>>() == std::optional<int>{7});

    const Schema schema{Field::String("path").optional()};
    const Config absent({}, schema);
    CHECK_FALSE(absent.get<std::optional<std::string>>("path").has_value());

    const Config explicit_null(make_table({{"path", Value{Null{}}}}), schema);
    CHECK_FALSE(explicit_null.get<std::optional<std::string>>("path").has_value());
    CHECK_THROWS_AS(Config(make_table({{"path", Value{Null{}}}}), Schema{Field::String("path")}),
                    Error);

    struct Child
    {
        int value = 0;
    };
    struct Parent
    {
        std::optional<Child> child;
    };

    const auto child = bind<Child>().field(Field::Int("value"), &Child::value);
    const auto parent = bind<Parent>().field(Field::Table("child", child.schema()).optional(),
                                             member(&Parent::child).convert_with(child));
    const auto restored = parent.from_config(
        Config(make_table({{"child", make_table({{"value", 3}})}}), parent.schema()));
    REQUIRE(restored.child.has_value());
    CHECK(restored.child->value == 3);

    const auto saved = parent.to_config(Parent{});
    CHECK(saved.values().at("child").holds<Null>());
}

TEST_CASE("Defaulted fields can map to optional members but reject empty values on saving")
{
    struct Settings
    {
        std::optional<int> count;
    };
    const auto binding =
        bind<Settings>().field(Field::Int("count").default_value(5), &Settings::count);
    const auto loaded = binding.from_config(Config({}, binding.schema()));
    CHECK(loaded.count == std::optional<int>{5});
    CHECK(binding.to_config(Settings{7}).get<int>("count") == 7);
    CHECK_THROWS_AS(binding.to_config(Settings{}), Error);
    CHECK_THROWS_AS(Config(make_table({{"count", Value{Null{}}}}), binding.schema()), Error);
}

TEST_CASE("Config and bindings share external destination converters")
{
    static_assert(!tiny_schema::detail::ConstructibleFromConfig<AtomList>);
    static_assert(!tiny_schema::detail::ConvertibleToConfig<AtomList>);
    const Config config(make_table({{"atoms", std::vector<int>{1, 4, 7}}}),
                        Schema{Field::Int("atoms").min(0).array()});
    const auto standard = config.get<std::vector<int>>("atoms");
    const auto application = config.get<AtomList>("atoms");
    REQUIRE(application.size() == 3);
    CHECK(application.at(0) == standard[0]);
    CHECK(application.at(2) == standard[2]);
    struct Record
    {
        AtomList atoms;
    };
    const auto binding = bind<Record>().field(Field::Int("atoms").min(0).array(), &Record::atoms);
    const auto record = binding.from_config(config);
    const auto saved = binding.to_config(record);
    CHECK(saved.get<std::vector<int>>("atoms") == standard);
    const Config rebuilt(make_table({{"atoms", application}}), binding.schema());
    CHECK(rebuilt.get<AtomList>("atoms").at(2) == 7);
    CHECK(saved.get<AtomList>("atoms").at(1) == 4);
    const Config excessive(make_table({{"atoms", std::vector<int>{1, 2, 3, 4, 5}}}),
                           binding.schema());
    CHECK_THROWS_AS(config.get<AtomList>("missing"), Error);
    CHECK_THROWS_AS(excessive.get<AtomList>("atoms"), Error);
    CHECK_THROWS_AS(binding.from_config(excessive), Error);
}

TEST_CASE("local converters give the same type a different representation")
{
    const auto table_point = make_converter<Point>(
        [](ValueView view)
        {
            auto table = view.as_table();
            return Point{table["x"].as<double>(), table["y"].as<double>()};
        },
        [](const Point& point) { return make_table_value({{"x", point.x}, {"y", point.y}}); });
    const Schema point_schema{Field::Float("x"), Field::Float("y").default_value(2.0)};
    const Config config(make_table({{"point", make_table({{"x", 1.0}})}}),
                        Schema{Field::Table("point", point_schema)});
    const auto point = config.get<Point>("point", table_point);
    CHECK(point.x == 1.0);
    CHECK(point.y == 2.0);
    CHECK_THROWS_AS(config.get<Point>("point"), Error);  // Default representation is an array.
    struct Record
    {
        Point point;
    };
    const auto members = bind<Record>().field(Field::Table("point", point_schema),
                                              member(&Record::point).convert_with(table_point));
    const auto properties = bind<Record>().field(
        Field::Table("point", point_schema),
        tiny_schema::property([](const Record& value) -> const Point& { return value.point; },
                              [](Record& value, Point point) { value.point = point; })
            .convert_with(table_point));
    CHECK(members.from_config(config).point.y == point.y);
    CHECK(properties.from_config(config).point.x == point.x);
    CHECK(properties.to_config(Record{point}).get<Point>("point", table_point).y == point.y);
    const auto encoded = to_value(point, table_point);
    CHECK(ValueView(encoded).as_table()["x"].as<double>() == 1.0);
}

TEST_CASE("container converters honor default and local element converters recursively")
{
    using Points = std::map<std::string, std::vector<Point>>;
    const Config config(
        make_table(
            {{"points",
              make_table({{"a", std::vector<std::array<double, 2>>{{1.0, 2.0}, {3.0, 4.0}}}})}}),
        Schema{Field::Map("points", Field::Float(no_name).array(2).array())});
    const auto points = config.get<Points>("points");
    const Value encoded_points = to_value(points);
    CHECK(ValueView(encoded_points).as<Points>().at("a")[0].y == 2.0);
    REQUIRE(points.at("a").size() == 2);
    CHECK(points.at("a")[1].y == 4.0);
    struct Record
    {
        Points points;
    };
    const auto binding = bind<Record>().field(
        Field::Map("points", Field::Float(no_name).array(2).array()), &Record::points);
    CHECK(binding.from_config(binding.to_config(Record{points})).points.at("a")[0].x == 1.0);

    const auto point =
        bind<Point>().field(Field::Float("x"), &Point::x).field(Field::Float("y"), &Point::y);
    const auto tables =
        bind<Record>().field(Field::Map("points", Type::array(Type::table(point.schema()))),
                             member(&Record::points).convert_with(point));
    const auto table_config = tables.to_config(Record{points});
    const Value encoded_tables = to_value(points, point);
    CHECK(ValueView(encoded_tables).as<Points>(point).at("a")[1].y == 4.0);
    CHECK(table_config.get<Points>("points", point).at("a")[1].x == 3.0);
    CHECK(tables.from_config(table_config).points.at("a")[0].y == 2.0);
    const Config single(make_table({{"point", point.write(Point{5.0, 6.0})}}),
                        Schema{Field::Table("point", point.schema())});
    CHECK(single.get<Point>("point", point).y == 6.0);
}

TEST_CASE("value views expose checked array and table access without storage containers")
{
    const Config config(
        make_table({{"items", std::vector<int>{2, 3}}, {"table", make_table({{"number", 7}})}}),
        Schema{Field::Int("items").array(), Field::Table("table", {Field::Int("number")})});
    auto array = config["items"].as_array();
    CHECK(array.size() == 2);
    CHECK_FALSE(array.empty());
    int sum = 0;
    for (auto value : array) sum += value.as<int>();
    CHECK(sum == 5);
    auto table = config["table"].as_table();
    CHECK(table.contains("number"));
    CHECK(table.size() == 1);
    for (auto [key, value] : table)
    {
        CHECK(key == "number");
        CHECK(value.as<int>() == 7);
    }
    CHECK_THROWS_AS(array.at(2), Error);
    CHECK_THROWS_AS(table.at("absent"), Error);
    CHECK_THROWS_AS(config["items"].as_table(), Error);
    CHECK_THROWS_AS(config["table"].as_array(), Error);
    try
    {
        array[1].as<std::string>();
        FAIL("Expected a conversion error");
    }
    catch (const Error& error)
    {
        CHECK(format_error(error).find("items[1]") != std::string::npos);
    }
}

TEST_CASE("default string converters own their output independently of borrowed inputs")
{
    char text[] = "hello";
    char* pointer = text;
    const char* const_pointer = text;
    const std::string_view slice(text + 1, 3);
    const Config config(
        make_table({{"array", text},
                    {"pointer", pointer},
                    {"const_pointer", const_pointer},
                    {"view", slice},
                    {"literal", "hello"}}),
        Schema{Field::String("array"), Field::String("pointer"), Field::String("const_pointer"),
               Field::String("view"), Field::String("literal")});
    text[1] = 'a';
    CHECK(config.get<std::string>("array") == "hello");
    CHECK(config.get<std::string>("pointer") == "hello");
    CHECK(config.get<std::string>("const_pointer") == "hello");
    CHECK(config.get<std::string>("view") == "ell");
    CHECK(config.get<std::string>("literal") == "hello");
}

TEST_CASE("write-only domain converters compose in containers and record getters")
{
    struct Label
    {
        std::string text;
        Config to_config() const
        {
            return Config(make_table({{"text", text}}), Schema{Field::String("text")});
        }
    };
    struct Record
    {
        Label label;
    };
    const auto binding =
        bind<Record>()
            .field(Field::Table("label", {Field::String("text")}),
                   tiny_schema::property([](const Record& record) { return record.label; }))
            .construct(
                [](const Config& config)
                { return Record{Label{config.get<Config>("label").get<std::string>("text")}}; });
    const auto restored = binding.from_config(binding.to_config(Record{Label{"hello"}}));
    CHECK(restored.label.text == "hello");
    const auto encoded = to_value(std::vector<Label>{{"first"}, {"second"}});
    CHECK(ValueView(encoded).as_array()[1].as<Config>().get<std::string>("text") == "second");
}

TEST_CASE("floating-point writers check the range of schema scalar storage")
{
    const auto value = to_value(1.25L);
    CHECK(ValueView(value).as<double>() == 1.25);
    if constexpr (std::numeric_limits<long double>::max() > std::numeric_limits<double>::max())
    {
        CHECK_THROWS_AS(to_value(std::numeric_limits<long double>::max()), Error);
        CHECK_THROWS_AS(to_value(std::numeric_limits<long double>::lowest()), Error);
    }
}

TEST_CASE("explicit converters support each direction independently through nested containers")
{
    const std::string_view text = "text";
    const auto encoded = to_value(text, converter<std::string_view>{});
    CHECK(ValueView(encoded).as<std::string>() == text);
    struct ReadOnly
    {
        int read(ValueView view) const
        {
            return view.as<int>() + 1;
        }
    };
    struct WriteOnly
    {
        Value write(const int& value) const
        {
            return to_value(value - 1);
        }
    };
    using Nested = std::map<std::string, std::vector<std::array<int, 2>>>;
    const Nested source{{"a", {{{2, 3}}, {{4, 5}}}}};
    const auto values = to_value(source, WriteOnly{});
    CHECK(ValueView(values).as<Nested>(ReadOnly{}) == source);
    CHECK(ValueView(values).as<Nested>().at("a")[0][0] == 1);
}

TEST_CASE("container conversion borrows a noncopyable element converter")
{
    struct Conversion
    {
        Conversion() = default;
        Conversion(const Conversion&) = delete;
        int read(ValueView view) const
        {
            return view.as<int>();
        }
        Value write(const int& value) const
        {
            return to_value(value);
        }
    };
    const Conversion conversion;
    const Config config(make_table({{"items", std::vector<int>{1, 2, 3}}}),
                        Schema{Field::Int("items").array()});
    const auto items = config.get<std::vector<int>>("items", conversion);
    const auto encoded = to_value(items, conversion);
    CHECK(ValueView(encoded).as<std::vector<int>>(conversion) == items);
}

TEST_CASE("a complete container converter takes precedence over element conversion")
{
    struct Conversion
    {
        std::vector<int> read(ValueView view) const
        {
            return {view.as<int>()};
        }
        Value write(const std::vector<int>& value) const
        {
            return to_value(value.at(0));
        }
    };
    const auto value = to_value(std::vector<int>{7}, Conversion{});
    CHECK(ValueView(value).as<int>() == 7);
    CHECK(ValueView(value).as<std::vector<int>>(Conversion{}) == std::vector<int>{7});
}
