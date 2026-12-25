// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Moritz Sallermann

#include <iostream>

#include "simulation_settings.hpp"

int main(int argc, char** argv)
{
    if (argc != 3)
    {
        std::cerr << "Usage: " << argv[0] << " INPUT.toml EFFECTIVE.toml\n";
        return 1;
    }

    try
    {
        const auto settings =
            tiny_schema::toml::load<simulation_example::SimulationSettings>(argv[1]);

        // Pass settings to the numerical code; archive all effective values alongside its results.
        tiny_schema::toml::write_file(settings, argv[2]);
        const auto restored =
            tiny_schema::toml::load<simulation_example::SimulationSettings>(argv[2]);
        if (restored != settings)
            throw tiny_schema::Error("The saved settings did not round-trip");

        std::cout << "Saved settings for " << settings.steps << " steps with seed "
                  << settings.seed << " to " << argv[2] << '\n';
    }
    catch (const std::exception& error)
    {
        std::cerr << tiny_schema::format_error(error) << '\n';
        return 1;
    }
}
