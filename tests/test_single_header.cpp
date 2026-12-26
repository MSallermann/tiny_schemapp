#include <cstdint>

#include <tiny_schema.hpp>

int main()
{
    using namespace tiny_schema;

    const Schema schema{Field::Int("count")};
    const TableValue raw = tiny_schema::toml::to_raw_parameters(::toml::parse("count = 1"));
    const Config config(raw, schema);
    const auto table = tiny_schema::toml::to_table(config);

    return table["count"].value<std::int64_t>() == 1 && config.get_single<int>("count") == 1 ? 0
                                                                                             : 1;
}
