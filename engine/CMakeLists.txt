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
	"source/Benchmark.cpp"
	"source/DebugClient.cpp"
	"source/DebugSettings.cpp"
	"source/SeeThrough.cpp"
	"source/Engine.cpp"
	"source/platform/Window.cpp"
	"source/core/Assert.cpp"
	"source/core/Error.cpp"
	"source/platform/Events.cpp"
	"source/platform/Platform.cpp"
	"source/platform/Input.cpp"
	"source/core/Log.cpp"
	"source/render/Renderer.cpp"
	"source/core/Filesystem.cpp"
	"source/voxel/VoxImport.cpp"
	"source/render/ImGuiLayer.cpp"
	"source/modules/ModuleBuilder.cpp"
	"source/modules/ModuleApi.cpp"
	"source/world/EntityStore.cpp"
	"source/world/World.cpp"
	"source/world/Terrain.cpp"
	"source/world/TerrainStreamer.cpp"
	"source/world/CharacterMotor.cpp"
	"source/player/Player.cpp"
)

# Native modules are loaded as libraries, with none of the WebAssembly runtime's sandboxing or reloading
if(SOLAR_NATIVE_MODULES)
	target_sources(solar_engine PRIVATE "source/modules/ModuleRuntimeNative.cpp")
else()
	target_sources(solar_engine PRIVATE "source/modules/ModuleRuntime.cpp")
endif()

add_library(solar::engine ALIAS solar_engine)

target_include_directories(solar_engine PUBLIC include)

# Private headers are included by their path under source/, never reaching anything that links the engine
# shaders/ is there for the .hlsli files the renderer shares with the shaders
target_include_directories(solar_engine PRIVATE source shaders)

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
target_link_libraries(solar_engine PRIVATE imgui) # Also keep out of public headers
target_link_libraries(solar_engine PRIVATE spdlog::spdlog) # Backend for solar::Log*, never exposed
target_link_libraries(solar_engine PRIVATE wasmtime::wasmtime) # Only source/modules/ includes it
target_link_libraries(solar_engine PRIVATE pfr) # Reads struct fields for the module API

# --- Shaders ---
# HLSL is compiled to SPIR-V at build time by dxc from the Vulkan SDK
# The game ships only the bytecode, so no compiler is needed at runtime.

find_program(DXC_EXECUTABLE dxc
	HINTS "$ENV{VULKAN_SDK}/Bin"
	DOC "DirectX Shader Compiler, used to produce SPIR-V"
	REQUIRED
)

# Compiled shaders sit next to the executable so the runtime can find them with
# a path relative to the binary rather than the working directory.
set(SOLAR_SHADER_OUTPUT_DIR "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/shaders")

# Every shader rebuilds when any of these changes. dxc does report what it included, but this is
# simpler than wiring that up and there are only a few
set(SOLAR_SHADER_INCLUDES
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/Fullscreen.frag.hlsl"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/SceneShared.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/TerrainDistance.hlsli"
)

# in_source: path relative to this directory. in_profile: dxc target profile.
function(solar_compile_shader in_source in_profile out_compiled)
	cmake_path(GET in_source STEM LAST_ONLY stem)  # "Fullscreen.vert.hlsl" -> "Fullscreen.vert"
	set(compiled "${SOLAR_SHADER_OUTPUT_DIR}/${stem}.spv")

	add_custom_command(
		OUTPUT "${compiled}"
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${SOLAR_SHADER_OUTPUT_DIR}"
		COMMAND "${DXC_EXECUTABLE}"
			-T ${in_profile}
			-E main
			-spirv
			-fspv-target-env=vulkan1.0
			$<$<NOT:$<CONFIG:Shipping>>:-Zi>
			-Fo "${compiled}"
			"${CMAKE_CURRENT_SOURCE_DIR}/${in_source}"
		DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${in_source}" ${SOLAR_SHADER_INCLUDES}
		COMMENT "Compiling shader ${in_source}"
		VERBATIM
		COMMAND_EXPAND_LISTS
	)

	set(${out_compiled} "${compiled}" PARENT_SCOPE)
endfunction()

solar_compile_shader("shaders/Fullscreen.vert.hlsl" vs_6_0 fullscreen_vert)
solar_compile_shader("shaders/Fullscreen.frag.hlsl" ps_6_0 fullscreen_frag)
solar_compile_shader("shaders/SceneBehind.frag.hlsl" ps_6_0 scene_behind)
solar_compile_shader("shaders/FadedSurfaces.frag.hlsl" ps_6_0 faded_surfaces)
solar_compile_shader("shaders/Present.frag.hlsl" ps_6_0 present_frag)
solar_compile_shader("shaders/TerrainDistanceX.comp.hlsl" cs_6_0 terrain_distance_x)
solar_compile_shader("shaders/TerrainDistanceY.comp.hlsl" cs_6_0 terrain_distance_y)
solar_compile_shader("shaders/TerrainDistanceZ.comp.hlsl" cs_6_0 terrain_distance_z)

# A custom target is what actually gets built; the custom commands above only run
# when something depends on their output.
add_custom_target(solar_shaders DEPENDS
	"${fullscreen_vert}"
	"${fullscreen_frag}"
	"${scene_behind}"
	"${faded_surfaces}"
	"${present_frag}"
	"${terrain_distance_x}"
	"${terrain_distance_y}"
	"${terrain_distance_z}"
)

# Anything linking the engine builds the shaders first.
add_dependencies(solar_engine solar_shaders)

# Show the HLSL in the IDE without compiling it as C++.
target_sources(solar_engine PRIVATE
	"shaders/Fullscreen.vert.hlsl"
	"shaders/Fullscreen.frag.hlsl"
	"shaders/SceneBehind.frag.hlsl"
	"shaders/FadedSurfaces.frag.hlsl"
	"shaders/Present.frag.hlsl"
	"shaders/TerrainDistanceX.comp.hlsl"
	"shaders/TerrainDistanceY.comp.hlsl"
	"shaders/TerrainDistanceZ.comp.hlsl"
	"shaders/SceneShared.hlsli"
	"shaders/TerrainDistance.hlsli"
)
set_source_files_properties(
	"shaders/Fullscreen.vert.hlsl"
	"shaders/Fullscreen.frag.hlsl"
	"shaders/SceneBehind.frag.hlsl"
	"shaders/FadedSurfaces.frag.hlsl"
	"shaders/Present.frag.hlsl"
	"shaders/TerrainDistanceX.comp.hlsl"
	"shaders/TerrainDistanceY.comp.hlsl"
	"shaders/TerrainDistanceZ.comp.hlsl"
	"shaders/SceneShared.hlsli"
	"shaders/TerrainDistance.hlsli"
	PROPERTIES HEADER_FILE_ONLY TRUE
)
