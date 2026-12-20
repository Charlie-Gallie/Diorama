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
# into, rather than a program whose main runs once and exits. Line tables are kept, so a module that
# stops is reported with the file and line it stopped at. Full debug info, for stepping through a
# module, would be several times the size and is what the native debug build is for
add_library(solar_module INTERFACE)
# Modules are built against the engine's own headers, so anything they share exists once, in the engine.
# glm is header-only, so its headers are all a module needs of it, and they are SYSTEM so its warnings stay its own
target_include_directories(solar_module INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/../engine/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/include"
)
target_include_directories(solar_module SYSTEM INTERFACE "${SOLAR_GLM_INCLUDE_DIR}")
target_compile_options(solar_module INTERFACE -fno-exceptions -gline-tables-only -Wall -Wextra -Wpedantic -Wundef)

# What a failed assert does inside a module, compiled into each one
target_sources(solar_module INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/source/Assert.cpp")

# The engine's flags, which its headers read. A module is built once for every configuration, so they
# are fixed here rather than following the engine's. A failed assert stops only the module, through
# the SDK's own handler
target_compile_definitions(solar_module INTERFACE
    SOLAR_LOG_LOCATION_ENABLED=1
    SOLAR_LOG_TRACE_ENABLED=1
    SOLAR_ASSERTS_ENABLED=1
)

# File names in a module's log lines and backtraces are written from the repository root, as
# game/base/sponge/Sponge.cpp, rather than as a path on the machine that built it
cmake_path(GET CMAKE_CURRENT_SOURCE_DIR PARENT_PATH solar_repository_dir)
target_compile_options(solar_module INTERFACE "-ffile-prefix-map=${solar_repository_dir}/=" "-fdebug-compilation-dir=.")

# A module calls engine functions through the engine's own declarations, with no definition anywhere
# in the module. allow-undefined turns each of those into an import, which the engine checks against
# its list of what modules may call when the module loads
target_link_options(solar_module INTERFACE -mexec-model=reactor -Wl,--allow-undefined)

# Each folder is one package of modules. base is the game itself
add_subdirectory(base)
