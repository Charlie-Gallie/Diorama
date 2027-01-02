# Everything the simulation needs, and nothing that draws, opens a window or listens to a keyboard. A
# dedicated server links only this. What a player sees and does is in client/, which builds on it

# Shared in the native setup, so the game and its native modules call one engine with one set of state.
# Every function is exported there, which is what lets a native module call the engine's declarations
# directly, as a .wasm module does through the module API
if(SOLAR_NATIVE_MODULES)
	add_library(solar_engine SHARED)
	set_target_properties(solar_engine PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
else()
	add_library(solar_engine STATIC)
endif()

target_sources(solar_engine PRIVATE
	"source/commands/Call.cpp"
	"source/commands/Commands.cpp"
	"source/commands/Parse.cpp"
	"source/commands/Registry.cpp"
	"source/core/Assert.cpp"
	"source/core/CrashLog.cpp"
	"source/core/Error.cpp"
	"source/core/FileLock.cpp"
	"source/core/Filesystem.cpp"
	"source/core/Log.cpp"
	"source/core/LogFile.cpp"
	"source/core/LogHistory.cpp"
	"source/modules/ModuleApi.cpp"
	"source/modules/ModuleBuilder.cpp"
	"source/net/LoopbackLink.cpp"
	"source/net/Messages.cpp"
	"source/packages/AssetPath.cpp"
	"source/packages/BlockFile.cpp"
	"source/packages/BlockOptionsFile.cpp"
	"source/packages/DrawingFile.cpp"
	"source/packages/MaterialFile.cpp"
	"source/packages/Package.cpp"
	"source/packages/TomlFile.cpp"
	"source/platform/Platform.cpp"
	"source/player/Player.cpp"
	"source/saves/WorldSave.cpp"
	"source/server/RunServer.cpp"
	"source/server/Server.cpp"
	"source/server/Terminal.cpp"
	"source/world/BlockOptions.cpp"
	"source/world/BlockTypes.cpp"
	"source/world/CallContext.cpp"
	"source/world/CharacterMotor.cpp"
	"source/world/ChunkBox.cpp"
	"source/world/ChunkGenerator.cpp"
	"source/world/ChunkLoader.cpp"
	"source/world/ChunkPacking.cpp"
	"source/world/EntityStore.cpp"
	"source/world/Terrain.cpp"
	"source/world/World.cpp"
)

# Native modules are loaded as libraries, with none of the WebAssembly runtime's sandboxing or reloading
if(SOLAR_NATIVE_MODULES)
	target_sources(solar_engine PRIVATE "source/modules/ModuleRuntimeNative.cpp")
else()
	target_sources(solar_engine PRIVATE "source/modules/ModuleRuntime.cpp")
endif()

add_library(solar::engine ALIAS solar_engine)

target_include_directories(solar_engine PUBLIC include)

# Private headers are included by their path under source/, and only by the engine itself
target_include_directories(solar_engine PRIVATE source)

# The client is the one thing outside that needs them, as it reads the world the server keeps. Linked
# PRIVATE there, so they go no further
add_library(solar_engine_internals INTERFACE)
add_library(solar::engine_internals ALIAS solar_engine_internals)
target_include_directories(solar_engine_internals INTERFACE source)
target_link_libraries(solar_engine_internals INTERFACE solar::engine)

# Lets a dev build read assets from the source tree, so saving a model shows up in a running
# game instead of waiting for the next build to copy it across. Shipping has no source tree
target_compile_definitions(solar_engine PRIVATE
	$<$<NOT:$<CONFIG:Shipping>>:SOLAR_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}/\">
)

# What a dev build runs to rebuild modules when their source changes, and where the result appears.
# The module build is plain Ninja with wasi-sdk's compiler, so it needs nothing from Visual Studio
target_compile_definitions(solar_engine PRIVATE
	$<$<NOT:$<CONFIG:Shipping>>:SOLAR_CMAKE_COMMAND=\"${CMAKE_COMMAND}\">
	$<$<NOT:$<CONFIG:Shipping>>:SOLAR_MODULE_BUILD_DIR=\"${SOLAR_MODULE_BUILD_DIR}\">
	$<$<NOT:$<CONFIG:Shipping>>:SOLAR_MODULE_OUTPUT_DIR=\"${SOLAR_MODULE_OUTPUT_DIR}\">
)

# What a native module's file ends in on this platform, such as .dll
if(SOLAR_NATIVE_MODULES)
	target_compile_definitions(solar_engine PRIVATE SOLAR_NATIVE_MODULE_SUFFIX=\"${CMAKE_SHARED_MODULE_SUFFIX}\")
endif()

# PUBLIC: feature flags must be identical in every target that links the engine
target_link_libraries(solar_engine PUBLIC solar::flags)
target_link_libraries(solar_engine PRIVATE solar::warnings)

# PUBLIC: glm types appear in public headers (solar/core/Math.hpp)
target_link_libraries(solar_engine PUBLIC glm::glm)

target_link_libraries(solar_engine PRIVATE SDL3::SDL3) # Keep SDL out of public headers
target_link_libraries(solar_engine PRIVATE spdlog::spdlog) # Backend for solar::Log*, never exposed
target_link_libraries(solar_engine PRIVATE wasmtime::wasmtime) # Only source/modules/ includes it
target_link_libraries(solar_engine PRIVATE pfr) # Reads struct fields for the module API, messages and saves
target_link_libraries(solar_engine PRIVATE tomlplusplus) # Only source/packages/ and source/saves/ include it

# Turns the addresses in a crash into functions and lines
if(WIN32)
	target_link_libraries(solar_engine PRIVATE dbghelp)
endif()
