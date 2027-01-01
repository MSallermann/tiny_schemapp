cmake_minimum_required(VERSION 3.24)
project(tiny_schema VERSION 0.1.0 LANGUAGES CXX)

# Keep the compiler command database available to clangd and other tooling.
option(TINY_SCHEMA_EXPORT_COMPILE_COMMANDS
    "Generate compile_commands.json for clangd and other tooling" ON)
if(TINY_SCHEMA_EXPORT_COMPILE_COMMANDS)
    set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

# A parent project may provide toml++ through FetchContent or add_subdirectory.
if(NOT TARGET tomlplusplus::tomlplusplus)
    find_package(tomlplusplus 3.4 CONFIG QUIET)
    if(NOT TARGET tomlplusplus::tomlplusplus)
        include(FetchContent)
        FetchContent_Declare(tomlplusplus
            GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
            GIT_TAG v3.4.0
        )
        FetchContent_MakeAvailable(tomlplusplus)
    endif()
endif()

add_library(tiny_schema INTERFACE)
add_library(tiny_schema::tiny_schema ALIAS tiny_schema)
target_compile_features(tiny_schema INTERFACE cxx_std_20)
target_include_directories(tiny_schema INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(tiny_schema INTERFACE tomlplusplus::tomlplusplus)

option(TINY_SCHEMA_BUILD_EXAMPLES "Build tiny_schema examples" OFF)
if(TINY_SCHEMA_BUILD_EXAMPLES)
    add_executable(tiny_schema_simulation examples/simulation.cpp)
    target_link_libraries(tiny_schema_simulation PRIVATE tiny_schema::tiny_schema)
endif()

option(TINY_SCHEMA_BUILD_SINGLE_HEADER_TEST "Build the generated single-header smoke test" OFF)
if(TINY_SCHEMA_BUILD_SINGLE_HEADER_TEST)
    enable_testing()
    add_executable(tiny_schema_single_header_test tests/test_single_header.cpp)
    target_compile_features(tiny_schema_single_header_test PRIVATE cxx_std_20)
    target_include_directories(tiny_schema_single_header_test PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/single_include")
    target_link_libraries(tiny_schema_single_header_test PRIVATE tomlplusplus::tomlplusplus)
    add_test(NAME tiny_schema_single_header COMMAND tiny_schema_single_header_test)
endif()

option(TINY_SCHEMA_BUILD_TESTS "Build tiny_schema tests" OFF)
if(TINY_SCHEMA_BUILD_TESTS)
    enable_testing()
    if(NOT TARGET doctest::doctest)
        find_package(doctest CONFIG QUIET)
        if(NOT TARGET doctest::doctest)
            include(FetchContent)
            # doctest 2.4.11 predates CMake 4's minimum policy version.
            if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM OR CMAKE_POLICY_VERSION_MINIMUM VERSION_LESS 3.5)
                set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
            endif()
            FetchContent_Declare(doctest
                URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.11.tar.gz
                DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            )
            FetchContent_MakeAvailable(doctest)
        endif()
    endif()
    add_executable(tiny_schema_tests
        tests/test_main.cpp
        tests/test_schema.cpp
        tests/test_schema_copy.cpp
        tests/test_schema_export.cpp
        tests/test_value_kinds.cpp
        tests/test_value_safety.cpp
        tests/test_recursion.cpp
        tests/test_recursive_bindings.cpp
        tests/test_diagnostics.cpp
        tests/test_properties.cpp
        tests/test_conversion_callbacks.cpp
        tests/test_conversion_context.cpp
        tests/test_bindings.cpp
        tests/test_tagged_storage.cpp
        tests/test_initialization.cpp
        tests/test_member_loading.cpp
        tests/test_converters.cpp
        tests/test_bounds.cpp
        tests/test_toml.cpp
        tests/test_writing.cpp
        tests/other_translation_unit.cpp
    )
    target_compile_definitions(tiny_schema_tests PRIVATE
        TINY_SCHEMA_TEST_INPUT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests"
        TINY_SCHEMA_EXAMPLE_INPUT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples"
    )
    target_link_libraries(tiny_schema_tests PRIVATE tiny_schema::tiny_schema doctest::doctest)
    add_test(NAME tiny_schema COMMAND tiny_schema_tests)
endif()

option(TINY_SCHEMA_BUILD_FUZZER "Build the Clang/libFuzzer validation target with sanitizers" OFF)
if(TINY_SCHEMA_BUILD_FUZZER)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR MSVC OR NOT UNIX)
        message(FATAL_ERROR "TINY_SCHEMA_BUILD_FUZZER requires Unix Clang with libFuzzer and compiler-rt")
    endif()
    add_executable(tiny_schema_fuzz_validation tests/fuzz_validation.cpp)
    target_link_libraries(tiny_schema_fuzz_validation PRIVATE tiny_schema::tiny_schema)
    target_compile_options(tiny_schema_fuzz_validation PRIVATE
        -g -O1 -fno-omit-frame-pointer
        -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all)
    target_link_options(tiny_schema_fuzz_validation PRIVATE
        -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all)
    # libFuzzer grows its first corpus directory. Keep generated inputs in the build tree.
    file(COPY tests/fuzz_corpus DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")
    enable_testing()
    add_test(NAME tiny_schema_fuzz_smoke COMMAND tiny_schema_fuzz_validation
        -runs=1000 -seed=1 -max_len=512 -timeout=5
        "${CMAKE_CURRENT_BINARY_DIR}/fuzz_corpus")
    set_tests_properties(tiny_schema_fuzz_smoke PROPERTIES TIMEOUT 90)
endif()
