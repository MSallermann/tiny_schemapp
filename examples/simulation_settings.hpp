// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <tiny_schema++/tiny_schema.hpp>

namespace simulation_example
{
using namespace tiny_schema;

struct MoveSettings
{
    std::string kind;
    double amplitude;

    static Schema schema()
    {
        return {Field::String("kind").allowed_values({"translate", "rotate"}),
                Field::Float("amplitude").greater_than(0.0).default_value(0.1)};
    }

    static MoveSettings from_config(const Config& config)
    {
        return {config.get_single<std::string>("kind"), config.get_single<double>("amplitude")};
    }

    Config to_config() const
    {
        return {make_table({{"kind", kind}, {"amplitude", amplitude}}), schema()};
    }

    bool operator==(const MoveSettings&) const = default;
};

struct OutputSettings
{
    std::string file;
    std::int64_t every;

    static Schema schema()
    {
        return {Field::String("file").default_value("trajectory.xyz"),
                Field::Int("every").min(1).default_value(100)};
    }

    static OutputSettings from_config(const Config& config)
    {
        return {config.get_single<std::string>("file"), config.get_single<std::int64_t>("every")};
    }

    Config to_config() const
    {
        return {make_table({{"file", file}, {"every", every}}), schema()};
    }

    bool operator==(const OutputSettings&) const = default;
};

struct SimulationSettings
{
    static constexpr int config_version = 1;

    std::int64_t steps;
    std::int64_t seed;
    double temperature;
    std::vector<std::vector<double>> box;
    OutputSettings output;
    std::vector<MoveSettings> moves;
    std::unordered_map<std::string, MoveSettings> presets;
    std::optional<std::string> initial_state_file;

    static Schema schema()
    {
        Schema result{// Version is required so an old file cannot silently acquire new semantics.
                      Field::Int("config_version").allowed_values({config_version}),
                      Field::Int("steps").min(1),
                      Field::Int("seed").min(0),
                      Field::Float("temperature").greater_than(0.0).default_value(300.0),
                      Field::Float("box").tensor({3, 3}),
                      Field::Table("output", OutputSettings::schema()),
                      Field::Table("moves", MoveSettings::schema()).array().min_elements(1),
                      Field::Map("presets", MoveSettings::schema()),
                      Field::String("initial_state_file").optional()};
        result.add_validator(
            [](const TableValue& values, std::string_view path)
            {
                const auto steps = get_single<std::int64_t>(values.at("steps"), path);
                const auto& output = values.at("output").get<TableValue>();
                const auto every = get_single<std::int64_t>(output.at("every"), path);
                if (every > steps)
                    throw Error("output.every must not exceed steps at '" + std::string{path} +
                                "'");
            });
        return result;
    }

    static SimulationSettings from_config(const Config& config)
    {
        SimulationSettings result{config.get_single<std::int64_t>("steps"),
                                  config.get_single<std::int64_t>("seed"),
                                  config.get_single<double>("temperature"),
                                  get_nested_array<double>(config.at("box"), "box"),
                                  config.get_single<OutputSettings>("output"),
                                  config.get_array<MoveSettings>("moves"),
                                  config.get_map<MoveSettings>("presets"),
                                  std::nullopt};
        if (config.contains("initial_state_file"))
            result.initial_state_file = config.get_single<std::string>("initial_state_file");
        return result;
    }

    Config to_config() const
    {
        auto values = make_table({{"config_version", config_version},
                                  {"steps", steps},
                                  {"seed", seed},
                                  {"temperature", temperature},
                                  {"box", box},
                                  {"output", output},
                                  {"moves", moves},
                                  {"presets", presets}});
        // An absent optional field stays absent, rather than becoming an empty string.
        if (initial_state_file)
            values.emplace("initial_state_file", to_value(*initial_state_file));
        return {values, schema()};
    }

    bool operator==(const SimulationSettings&) const = default;
};
}  // namespace simulation_example
