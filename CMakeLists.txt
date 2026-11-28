cmake_minimum_required(VERSION 3.28)

option(REALMS_WERROR "Warnings as errors" ON)
option(REALMS_TRACY "Instrumentation with Tracy" OFF)
option(REALMS_BUILD_TESTS "Build the tests" ON)
option(REALMS_BUILD_BENCH "Build the performance bench" ON)
# OFF: only the core (simulation, sound, network, configuration), the tests and the
# benches, without SDL3, imgui, spdlog or dxc. Useful for tourneys and tests on machines
# without a graphical environment, or with the system's EnTT, toml++ and doctest, without vcpkg.
option(REALMS_BUILD_GAME "Build the windowed executable (SDL3, imgui, shaders)" ON)

# The manifest features must be set before project(), which is when
# the vcpkg toolchain installs the dependencies.
if(REALMS_TRACY)
    list(APPEND VCPKG_MANIFEST_FEATURES "tracy")
endif()

project(realms
    VERSION 0.0.1
    DESCRIPTION "Realms: medieval real-time strategy with a logistics layer (working title)"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "Build outside the source tree: cmake --preset <name>")
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(CompilerWarnings)

if(REALMS_BUILD_GAME)
    find_package(SDL3 CONFIG REQUIRED)
    # SDL3Config.cmake marks SDL3::Headers with SYSTEM 0, so its include arrives as a plain -I
    # and our warnings (-Wold-style-cast with clang-cl, for example) fire inside
    # the SDL headers. It is set back to SYSTEM, like the rest of the dependencies.
    if(TARGET SDL3::Headers)
        set_property(TARGET SDL3::Headers PROPERTY SYSTEM 1)
    endif()
    find_package(imgui CONFIG REQUIRED)
    find_package(spdlog CONFIG REQUIRED)
endif()
find_package(EnTT CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)
if(REALMS_TRACY)
    find_package(Tracy CONFIG REQUIRED)
endif()

add_subdirectory(src)

if(REALMS_BUILD_BENCH)
    add_subdirectory(bench)
endif()

if(REALMS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
