#include <tiny_schema++/tiny_schema.hpp>

tiny_schema::TableValue load_from_other_translation_unit(std::string_view filename)
{
    return tiny_schema::file_to_raw_parameters(filename);
}

std::string write_from_other_translation_unit(const tiny_schema::Config& parameters)
{
    return tiny_schema::to_toml_string(parameters);
}
