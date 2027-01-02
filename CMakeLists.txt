cmake_minimum_required(VERSION 3.28)

project(SolarEngine VERSION 0.1.0 LANGUAGES C CXX) # Using C for SDL3

set(CMAKE_CXX_STANDARD 20) # Set C++20
set(CMAKE_CXX_STANDARD_REQUIRED ON) # Fail if C++20 isn't available
set(CMAKE_CXX_SCAN_FOR_MODULES OFF) # No C++20 named modules are used, and scanning for them costs a step per file
set(CMAKE_CXX_EXTENSIONS OFF) # Disable MSVC extensions so that it still compiles on Linux

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CONFIGURATION_TYPES "Debug;Development;Shipping" CACHE STRING "" FORCE)

# The checks that /RTC1 adds cannot be mixed with optimizing, which a few files are in Debug too.
# Our other targets get them back through solar_warnings. The other two are what the compiler does without them
string(REGEX REPLACE "/(RTC1|Od|Ob0)" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")

set(CMAKE_CXX_FLAGS_DEVELOPMENT "${CMAKE_CXX_FLAGS_RELEASE}")
string(REPLACE "/DNDEBUG" "" CMAKE_CXX_FLAGS_DEVELOPMENT "${CMAKE_CXX_FLAGS_DEVELOPMENT}")
set(CMAKE_CXX_FLAGS_SHIPPING "${CMAKE_CXX_FLAGS_RELEASE}")

set(CMAKE_C_FLAGS_DEVELOPMENT "${CMAKE_C_FLAGS_RELEASE}") # SDL3 is C
string(REPLACE "/DNDEBUG" "" CMAKE_C_FLAGS_DEVELOPMENT "${CMAKE_C_FLAGS_DEVELOPMENT}")
set(CMAKE_C_FLAGS_SHIPPING "${CMAKE_C_FLAGS_RELEASE}")

set(CMAKE_EXE_LINKER_FLAGS_DEVELOPMENT "${CMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO}")
set(CMAKE_EXE_LINKER_FLAGS_SHIPPING "${CMAKE_EXE_LINKER_FLAGS_RELEASE} /debug")

set(CMAKE_SHARED_LINKER_FLAGS_DEVELOPMENT "${CMAKE_SHARED_LINKER_FLAGS_RELWITHDEBINFO}") # SDL3.dll
set(CMAKE_SHARED_LINKER_FLAGS_SHIPPING "${CMAKE_SHARED_LINKER_FLAGS_RELEASE} /debug")

set(CMAKE_MODULE_LINKER_FLAGS_DEVELOPMENT "${CMAKE_MODULE_LINKER_FLAGS_RELWITHDEBINFO}") # Native game modules

set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "ProgramDatabase")

# Executables and DLLs share one directory per config so SDL3.dll sits next to client.exe
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Builds the game's modules as native libraries instead of WebAssembly, so Visual Studio's debugger can
# step through them. Set by the windows-x64-native preset, which has its own build folder and no Shipping.
# The engine becomes a shared library here, so modules call into the same engine the game runs
option(SOLAR_NATIVE_MODULES "Build modules natively, for debugging them" OFF)

if(SOLAR_NATIVE_MODULES)
    # Static libraries linked into a shared one have to be position independent on Linux and macOS
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

include(FetchContent)
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.4.16
    GIT_SHALLOW    TRUE
    SYSTEM EXCLUDE_FROM_ALL)

# Dear ImGui ships no CMakeLists.txt, so MakeAvailable only
# downloads it and the target below is made ourself
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.92.9b
    GIT_SHALLOW    TRUE
    SYSTEM EXCLUDE_FROM_ALL)

# spdlog is built as a compiled library rather than header-only, so fmt is not
# pulled into every translation unit that logs.
FetchContent_Declare(spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG        v1.17.0
    GIT_SHALLOW    TRUE
    SYSTEM EXCLUDE_FROM_ALL)

FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.3
    GIT_SHALLOW    TRUE
    SYSTEM EXCLUDE_FROM_ALL)

# Boost.PFR lists a plain struct's fields with no annotation, which is how a struct crosses into a
# module. Header-only, and needs nothing else from Boost. Only its headers are used, so SOURCE_SUBDIR
# points somewhere with no CMakeLists.txt and the target below is made ourself
FetchContent_Declare(pfr
    GIT_REPOSITORY https://github.com/boostorg/pfr.git
    GIT_TAG        boost-1.93.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  headers-only
    SYSTEM EXCLUDE_FROM_ALL)

# toml++ reads the text files a package is described in. Header-only, and made into a target ourself like PFR
FetchContent_Declare(tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG        v3.5.3
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  headers-only
    SYSTEM EXCLUDE_FROM_ALL)

# Use std::format (C++20) instead of the bundled fmt.
set(SPDLOG_USE_STD_FORMAT ON CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(SDL3 imgui spdlog glm pfr tomlplusplus)

add_library(pfr INTERFACE)
target_include_directories(pfr SYSTEM INTERFACE "${pfr_SOURCE_DIR}/include")

add_library(tomlplusplus INTERFACE)
target_include_directories(tomlplusplus SYSTEM INTERFACE "${tomlplusplus_SOURCE_DIR}/include")

add_library(imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/imgui_demo.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_sdlgpu3.cpp"
)

# SYSTEM so ImGui's own warnings stay out of the build output
target_include_directories(imgui SYSTEM PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)

# The ImGui backend headers need SDL
# This stops at solar_client (which links imgui privately) so SDL still does not reach engine consumers
target_link_libraries(imgui PUBLIC SDL3::SDL3)

set_target_properties(imgui PROPERTIES FOLDER "ThirdParty")
set_target_properties(spdlog PROPERTIES FOLDER "ThirdParty")

# --- WebAssembly ---
# Wasmtime runs modules and wasi-sdk compiles them. Both are fetched prebuilt, so building needs
# neither Rust (which Wasmtime is written in) nor a compiler installed by hand.
# Nothing here cross compiles, so the machine building is the machine running.
if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
    set(solar_host_arch x86_64)
elseif(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
    set(solar_host_arch arm64)
else()
    message(FATAL_ERROR "No prebuilt Wasmtime or wasi-sdk is set up for ${CMAKE_HOST_SYSTEM_PROCESSOR}")
endif()

if(CMAKE_HOST_WIN32)
    set(solar_host_os windows)
elseif(CMAKE_HOST_APPLE)
    set(solar_host_os macos)
else()
    set(solar_host_os linux)
endif()

set(solar_host "${solar_host_arch}-${solar_host_os}")

# Wasmtime spells arm64 as aarch64, and only the Windows build comes as a zip
set(WASMTIME_VERSION 51.0.2)
set(wasmtime_sha256_x86_64-windows 347b94aa34323358debd03a4cdba15e04a8daeb6db0073d1d11d8e3545e21962)
set(wasmtime_sha256_arm64-windows 85f2dd075c0bb76bba7a86888ef719fb8cf88c35515fce8bffdd9f5ea62c9f4d)
set(wasmtime_sha256_x86_64-linux f3ba9833ebf8de262d21e1fa0c3ad584911d4525719d17c4ad912edf3efdfd72)
set(wasmtime_sha256_arm64-linux 8862c10642ebab729ee64531c776f2002839d8851e6ff7079654ec4396562028)
set(wasmtime_sha256_x86_64-macos ba02b2f71a1ab8029f1ab9b1004afb8c09474390a293812f73f832a020790049)
set(wasmtime_sha256_arm64-macos 74f4af5c75168c6ddd10003459519e2bbb5dcb783fc51c25faa400d0a83e899c)

string(REPLACE "arm64" "aarch64" wasmtime_host "${solar_host}")
if(CMAKE_HOST_WIN32)
    set(wasmtime_archive "wasmtime-v${WASMTIME_VERSION}-${wasmtime_host}-c-api.zip")
else()
    set(wasmtime_archive "wasmtime-v${WASMTIME_VERSION}-${wasmtime_host}-c-api.tar.xz")
endif()

FetchContent_Declare(wasmtime
    URL      "https://github.com/bytecodealliance/wasmtime/releases/download/v${WASMTIME_VERSION}/${wasmtime_archive}"
    URL_HASH SHA256=${wasmtime_sha256_${solar_host}}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

set(WASI_SDK_VERSION 35)
set(wasi_sdk_sha256_x86_64-windows 1b7b1a913800d15a033e70ec0d2ea5809023e683e08d0d57fd88c752545935ab)
set(wasi_sdk_sha256_arm64-windows 954213d3a1dd008ae82d0b028a1721f51dc1dd4c41b1ec12595b8c7ebff4e7c5)
set(wasi_sdk_sha256_x86_64-linux 92848e3c1e3ba924d88489232ab916af7e7ff143ae9dd5f0e437ee0ba4e88d72)
set(wasi_sdk_sha256_arm64-linux 9f80f1cf1a9fcbcd205a9ac1f0a73b3e979b1f21a91838969429a4fd6401c76d)
set(wasi_sdk_sha256_x86_64-macos 6499bc021cfe4d9130505ea54e3fa2334c994db8839051fb400eefbbe55f3b52)
set(wasi_sdk_sha256_arm64-macos 257b6c4cf1fa06006418c59e7c53a5ccf7d7020a8f18698ddef5550c17db3109)

# About 650 MB on Windows, downloaded once per build directory
FetchContent_Declare(wasi_sdk
    URL      "https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-${WASI_SDK_VERSION}/wasi-sdk-${WASI_SDK_VERSION}.0-${solar_host}.tar.gz"
    URL_HASH SHA256=${wasi_sdk_sha256_${solar_host}}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# Neither has a CMakeLists.txt, so this only downloads them. The native setup compiles no WebAssembly,
# so it skips the large one
FetchContent_MakeAvailable(wasmtime)

if(NOT SOLAR_NATIVE_MODULES)
    FetchContent_MakeAvailable(wasi_sdk)
endif()

# On Windows the DLL is used rather than the static library, which was built against the release
# C runtime and would clash with the debug one in Debug builds. Untested on Linux and macOS
if(WIN32)
    add_library(wasmtime SHARED IMPORTED)
    set_target_properties(wasmtime PROPERTIES
        IMPORTED_LOCATION "${wasmtime_SOURCE_DIR}/lib/wasmtime.dll"
        IMPORTED_IMPLIB "${wasmtime_SOURCE_DIR}/lib/wasmtime.dll.lib")
else()
    add_library(wasmtime STATIC IMPORTED)
    set_target_properties(wasmtime PROPERTIES
        IMPORTED_LOCATION "${wasmtime_SOURCE_DIR}/lib/libwasmtime.a")
    if(NOT APPLE)
        set_property(TARGET wasmtime PROPERTY INTERFACE_LINK_LIBRARIES pthread dl m)
    endif()
endif()

set_target_properties(wasmtime PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${wasmtime_SOURCE_DIR}/include")
add_library(wasmtime::wasmtime ALIAS wasmtime)

# --- Feature flags ----
# Carried on an interface target and linked PUBLIC through the engine, so every target agrees.
# Defined as 1/0 rather than defined/undefined
# a misspelling in an #if is then a warning rather just being off
add_library(solar_flags INTERFACE)
add_library(solar::flags ALIAS solar_flags)

target_compile_definitions(solar_flags INTERFACE
    SOLAR_SHIPPING=$<IF:$<CONFIG:Shipping>,1,0>

    # __FILE__ must not reach a shipped binary, and trace arguments should not
    # even be evaluated there.
    SOLAR_LOG_LOCATION_ENABLED=$<IF:$<CONFIG:Shipping>,0,1>
    SOLAR_LOG_TRACE_ENABLED=$<IF:$<CONFIG:Shipping>,0,1>

    SOLAR_ASSERTS_ENABLED=$<IF:$<CONFIG:Shipping>,0,1>

    # Whether the validation layers can be turned on, which the debug panel does. They slow every frame down
    SOLAR_GPU_VALIDATION_ENABLED=$<IF:$<CONFIG:Shipping>,0,1>

    # Playing the game from a file of commands, one frame at a time, with --script
    SOLAR_DEV_SCRIPT_ENABLED=$<IF:$<CONFIG:Shipping>,0,1>

    # Keys that open the developer tools or change how the world is shaded
    SOLAR_DEBUG_KEYS_ENABLED=$<IF:$<CONFIG:Shipping>,0,1>

    # Saving a module's source rebuilds it while the game runs. Needs the source tree and the compiler, so never
    # shipped. Not for native modules, since Windows locks a loaded library and the debugger locks its symbols
    SOLAR_MODULE_REBUILD_ENABLED=$<IF:$<OR:$<CONFIG:Shipping>,$<BOOL:${SOLAR_NATIVE_MODULES}>>,0,1>
)

# --- Warnings ---
# Linked PRIVATE by our own targets only, so third-party code keeps its own settings
# C4668 and -Wundef are what make an undefined flag in an #if a warning, which /W4 alone leaves off
add_library(solar_warnings INTERFACE)
add_library(solar::warnings ALIAS solar_warnings)

set(SOLAR_IS_NOT_CLIENT "$<NOT:$<STREQUAL:$<TARGET_PROPERTY:NAME>,solar_client>>")

target_compile_options(solar_warnings INTERFACE
    $<$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>:/W4 /w14668>
    $<$<AND:$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>,$<CONFIG:Debug>,${SOLAR_IS_NOT_CLIENT}>:/RTC1>
    $<$<NOT:$<CXX_COMPILER_FRONTEND_VARIANT:MSVC>>:-Wall -Wextra -Wpedantic -Wundef>
)

# --- Game files ---
# What the game reads besides its modules: assets and what each package says about itself.
# Copied next to the executable so paths can be resolved from SDL_GetBasePath rather than the working directory,
# which differs between F5, a shortcut and a shipped install.
# copy_directory_if_different runs every build but only touches files that actually changed.
# The assets are removed first, as the game takes every block and model it finds and would keep the deleted ones.
add_custom_target(game_files ALL
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/game/base/assets"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${CMAKE_SOURCE_DIR}/game/base/assets"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/game/base/assets"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_SOURCE_DIR}/game/base/package.toml"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/game/base/package.toml"
    COMMENT "Copying game files"
    VERBATIM
)

# --- Modules ---
# game/ is compiled to WebAssembly by wasi-sdk, so it is a CMake project of its own, built from this one.
# Built every time, which costs next to nothing because Ninja inside it decides what is out of date.
# The .wasm files land beside the executable, which is where a shipped game finds them. Dev builds read
# them straight from the module build instead, so a rebuild while the game runs needs no copy step
# The engine runs this build itself when module sources change, so it needs to know where it is and
# where the .wasm files appear
set(SOLAR_MODULE_BUILD_DIR "${CMAKE_BINARY_DIR}/game")
set(SOLAR_MODULE_OUTPUT_DIR "${SOLAR_MODULE_BUILD_DIR}/out")

if(NOT SOLAR_NATIVE_MODULES)
    include(ExternalProject)
    ExternalProject_Add(game_modules
        SOURCE_DIR "${CMAKE_SOURCE_DIR}/game"
        BINARY_DIR "${SOLAR_MODULE_BUILD_DIR}"
        CMAKE_GENERATOR Ninja
        CMAKE_ARGS
            "-DCMAKE_TOOLCHAIN_FILE=${wasi_sdk_SOURCE_DIR}/share/cmake/wasi-sdk-p1.cmake"
            "-DWASI_SDK_PREFIX=${wasi_sdk_SOURCE_DIR}"
            "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
            "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=${SOLAR_MODULE_OUTPUT_DIR}"
            "-DSOLAR_GLM_INCLUDE_DIR=${glm_SOURCE_DIR}"
            -DCMAKE_BUILD_TYPE=Release
        BUILD_COMMAND "${CMAKE_COMMAND}" "-DBUILD_DIR=${SOLAR_MODULE_BUILD_DIR}" -P "${CMAKE_SOURCE_DIR}/game/BuildLocked.cmake"
        BUILD_ALWAYS TRUE
        INSTALL_COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${SOLAR_MODULE_OUTPUT_DIR}"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/game"
    )
endif()

# Windows finds a DLL beside the executable, and Wasmtime's arrives in the build folder rather than
# being built into it like SDL3.dll. Copied once here rather than by each executable, as two of them
# linking at the same moment would both write the file, and one would fail
add_custom_target(runtime_dlls)

if(WIN32)
    add_custom_command(TARGET runtime_dlls POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different $<TARGET_FILE:wasmtime::wasmtime> "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>"
        VERBATIM
    )
endif()

add_subdirectory(engine)
add_subdirectory(client)
add_subdirectory(devtools)
add_subdirectory(apps/client)
add_subdirectory(apps/server)

# Native modules are ordinary targets of this build, linking the engine directly
if(SOLAR_NATIVE_MODULES)
    add_subdirectory(game)
endif()
