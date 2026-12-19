# Modules are compiled to WebAssembly by wasi-sdk's clang rather than by the compiler that builds the
# engine, so this is a project of its own, which the main build runs as an ExternalProject. Always
# optimised, because a module runs the same whichever configuration the engine was built in
cmake_minimum_required(VERSION 3.28)

project(SolarModules LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF) # No C++20 named modules are used, and scanning for them costs a step per file
set(CMAKE_CXX_EXTENSIONS OFF)

# The main build says where the .wasm files go, because the engine reads them from there. The toolchain
# file asks for .wasm too, but CMake's own platform defaults replace it when project() runs
set(CMAKE_EXECUTABLE_SUFFIX ".wasm")

# What every module links. No exceptions, as in the engine. A reactor is a library the engine calls
# into, rather than a program whose main runs once and exits. Debug info is stripped, which is most of
# a module's size, but function names are kept so a crash still says which function it happened in
add_library(solar_module INTERFACE)
# Modules are built against the engine's own headers, so anything they share exists once, in the engine.
# glm is header-only, so its headers are all a module needs of it, and they are SYSTEM so its warnings stay its own
target_include_directories(solar_module INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/../engine/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/include"
)
target_include_directories(solar_module SYSTEM INTERFACE "${SOLAR_GLM_INCLUDE_DIR}")
target_compile_options(solar_module INTERFACE -fno-exceptions -Wall -Wextra -Wpedantic -Wundef)
target_link_options(solar_module INTERFACE -mexec-model=reactor -Wl,--strip-debug)

add_executable(hello "hello/Hello.cpp")
target_link_libraries(hello PRIVATE solar_module)
