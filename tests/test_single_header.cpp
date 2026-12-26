#include <cstdint>

#include <tiny_schema.hpp>

int main()
{
    using namespace tiny_schema;

    Schema schema{Field::Int("count")};
    schema.add_validator(
        [](const Config& config, std::string_view)
        {
            if (config.get_single<int>("count") != 1)
                throw Error("Expected count to be one");
        });
    const TableValue raw = tiny_schema::toml::to_raw_parameters(::toml::parse("count = 1"));
    const Config config(raw, schema);
    const auto table = tiny_schema::toml::to_table(config);

    return table["count"].value<std::int64_t>() == 1 && config.get_single<int>("count") == 1 ? 0
                                                                                             : 1;
}
