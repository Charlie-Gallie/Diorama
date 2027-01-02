# The game's modules, built one of two ways:
#
#   WebAssembly  normally. Compiled by wasi-sdk's clang rather than the compiler that builds the engine,
#                so this is a project of its own, which the main build runs as an ExternalProject
#   native       in the windows-x64-native preset, for stepping through modules in Visual Studio. The main
#                build includes this folder, and each module is a library linking the engine directly
#
# A package's CMakeLists.txt declares its modules with solar_add_module and never needs to know which
cmake_minimum_required(VERSION 3.28)

if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    # --- WebAssembly ---
    # Always optimised, because a module runs the same whichever configuration the engine was built in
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
    # module, would be several times the size and is what the native build is for
    add_library(solar_module INTERFACE)
    # Modules are built against the engine's own headers, so anything they share exists once, in the engine.
    # glm is header-only, so its headers are all a module needs of it, and they are SYSTEM so its warnings stay its own
    target_include_directories(solar_module INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/../engine/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/include"
    )
    target_include_directories(solar_module SYSTEM INTERFACE "${SOLAR_GLM_INCLUDE_DIR}")
    target_compile_options(solar_module INTERFACE -fno-exceptions -gline-tables-only -Wall -Wextra -Wpedantic -Wundef)

    # The SDK's own half of what crosses between a module and the engine, compiled into each one
    target_sources(solar_module INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/source/Assert.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/source/Commands.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/source/Functions.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/source/Memory.cpp"
    )

    # The engine's flags, which its headers read. A module is built once for every configuration, so they
    # are fixed here rather than following the engine's. A failed assert stops only the module, through
    # the SDK's own handler
    target_compile_definitions(solar_module INTERFACE
        SOLAR_LOG_LOCATION_ENABLED=1
        SOLAR_LOG_TRACE_ENABLED=1
        SOLAR_ASSERTS_ENABLED=1
    )

    # File names in a module's log lines and backtraces are written from the repository root, as
    # game/base/player/Player.cpp, rather than as a path on the machine that built it
    cmake_path(GET CMAKE_CURRENT_SOURCE_DIR PARENT_PATH solar_repository_dir)
    target_compile_options(solar_module INTERFACE "-ffile-prefix-map=${solar_repository_dir}/=" "-fdebug-compilation-dir=.")

    # A module calls engine functions through the engine's own declarations, with no definition anywhere
    # in the module. allow-undefined turns each of those into an import, which the engine checks against
    # its list of what modules may call when the module loads
    target_link_options(solar_module INTERFACE -mexec-model=reactor -Wl,--allow-undefined)

    # Each package's modules land in a folder of its own, so two packages can use the same module name
    function(solar_add_module in_name)
        cmake_path(GET CMAKE_CURRENT_SOURCE_DIR FILENAME package)
        add_executable(${in_name} ${ARGN})
        target_link_libraries(${in_name} PRIVATE solar_module)
        set_target_properties(${in_name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${package}")
    endfunction()
else()
    # --- Native ---
    # The engine's flags, warnings and headers all come through the engine, exactly as for the client. A
    # failed assert uses the engine's own handler, which breaks into the debugger
    add_library(solar_module INTERFACE)
    target_include_directories(solar_module INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/../sdk/include")
    target_link_libraries(solar_module INTERFACE solar::engine solar::warnings)

    # What the client depends on, as it depends on the WebAssembly build otherwise
    add_custom_target(game_modules)

    # Beside the executable, in a folder per package, where the engine looks for them. No lib prefix on
    # Linux and macOS, so the name is the same everywhere
    function(solar_add_module in_name)
        cmake_path(GET CMAKE_CURRENT_SOURCE_DIR FILENAME package)
        add_library(${in_name} MODULE ${ARGN})
        target_link_libraries(${in_name} PRIVATE solar_module)
        set_target_properties(${in_name} PROPERTIES
            PREFIX ""
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/game/${package}"
        )
        add_dependencies(game_modules ${in_name})
    endfunction()
endif()

# Each folder is one package of modules. base is the game itself
add_subdirectory(base)
