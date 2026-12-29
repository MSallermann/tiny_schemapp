#include <doctest/doctest.h>
#include <tiny_schema++/schema.hpp>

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
using application::AtomList;
using application::Point;

TEST_CASE("Config and bindings share external destination converters")
{
    static_assert(!ConstructibleFromConfig<AtomList>);
    static_assert(!ConvertibleToConfig<AtomList>);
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
    const auto members =
        bind<Record>().field(Field::Table("point", point_schema), &Record::point, table_point);
    const auto properties = bind<Record>().field(
        Field::Table("point", point_schema),
        [](const Record& value) -> const Point& { return value.point; },
        [](Record& value, Point point) { value.point = point; }, table_point);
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
    const auto tables = bind<Record>().field(
        Field::Map("points", Type::array(Type::table(point.schema()))), &Record::points, point);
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
