# Setup

The examples use C++20 and CMake. Put this repository at
`external/tiny_schema++` inside your application, then create this `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.24)
project(simulation LANGUAGES CXX)

add_subdirectory(external/tiny_schema++)
add_executable(simulation main.cpp)
target_link_libraries(simulation PRIVATE tiny_schema::tiny_schema)
```

The target supplies the include paths, C++20 requirement, and toml++ dependency.
CMake reuses an available toml++ target or package, otherwise downloads it.

Each example provides a complete `main.cpp` and an `input.toml`. Save both in
your application's directory, then build and run there:

```sh
cmake -S . -B build
cmake --build build
./build/simulation
```

The program reads `input.toml` from its working directory and writes
`effective.toml` there. Each run replaces that output file.

For other layouts and offline builds, see [build details](development.md#build-and-tests).
A generated single header is also available as `single_include/tiny_schema.hpp`;
its TOML support still requires the external toml++ headers.

Continue with **[1. Load and save settings](examples/load-and-save.md)**.
