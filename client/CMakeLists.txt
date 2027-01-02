# What a player sees and does: the window, input, the camera, the renderer and what is read from the world
# to draw it. A library rather than part of apps/client, because the studio will be built from it too
add_library(solar_client STATIC
	"source/client/Benchmark.cpp"
	"source/client/BlockEffects.cpp"
	"source/client/BlockLooks.cpp"
	"source/client/Client.cpp"
	"source/client/Console.cpp"
	"source/client/DebugSettings.cpp"
	"source/client/DevScript.cpp"
	"source/client/FrameRate.cpp"
	"source/client/ModelFiles.cpp"
	"source/client/RunClient.cpp"
	"source/cutaway/BlockFader.cpp"
	"source/cutaway/BuildingCuts.cpp"
	"source/cutaway/Buildings.cpp"
	"source/cutaway/Cutaway.cpp"
	"source/cutaway/RoomLight.cpp"
	"source/cutaway/RoomShape.cpp"
	"source/cutaway/RoomView.cpp"
	"source/platform/Events.cpp"
	"source/platform/Input.cpp"
	"source/platform/Window.cpp"
	"source/player/Controls.cpp"
	"source/player/FollowCamera.cpp"
	"source/player/Steering.cpp"
	"source/player/WalkKeys.cpp"
	"source/render/ChunkAge.cpp"
	"source/render/FrameCapture.cpp"
	"source/render/ImGuiLayer.cpp"
	"source/render/AirDistances.cpp"
	"source/render/Renderer.cpp"
	"source/voxel/VoxImport.cpp"
	"source/world/RoomMap.cpp"
	"source/world/EntityView.cpp"
	"source/world/TerrainView.cpp"
)
add_library(solar::client ALIAS solar_client)

# Finding the rooms goes through millions of blocks, which takes seconds without optimizing, and the walls wait for it.
# So these are optimized in Debug as well. Take one out of the list to step through it
if(MSVC)
	set_source_files_properties(
		"source/cutaway/BlockFader.cpp"
		"source/cutaway/BuildingCuts.cpp"
		"source/cutaway/Buildings.cpp"
		"source/cutaway/RoomLight.cpp"
		"source/cutaway/RoomShape.cpp"
		"source/cutaway/RoomView.cpp"
		"source/world/RoomMap.cpp"
		PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Debug>:/O2>"
	)
endif()

target_include_directories(solar_client PUBLIC include)

# shaders/ is there for the .hlsli files the renderer shares with the shaders
target_include_directories(solar_client PRIVATE source shaders)

target_link_libraries(solar_client PUBLIC solar::engine)
target_link_libraries(solar_client PRIVATE solar::engine_internals solar::warnings)
target_link_libraries(solar_client PRIVATE SDL3::SDL3) # Keep SDL out of public headers
target_link_libraries(solar_client PRIVATE imgui) # Also keep out of public headers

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
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/Color.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/Cutaway.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/Scene.frag.hlsl"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/SceneShared.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/SceneTrace.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/TerrainDistance.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/shaders/TerrainPass.hlsli"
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
solar_compile_shader("shaders/Scene.frag.hlsl" ps_6_0 scene_frag)
solar_compile_shader("shaders/SceneDetailed.frag.hlsl" ps_6_0 scene_detailed_frag)
solar_compile_shader("shaders/Beam.frag.hlsl" ps_6_0 beam_frag)
solar_compile_shader("shaders/SunBeam.frag.hlsl" ps_6_0 sun_beam_frag)
solar_compile_shader("shaders/FrameBlend.frag.hlsl" ps_6_0 frame_blend)
solar_compile_shader("shaders/Present.frag.hlsl" ps_6_0 present_frag)
solar_compile_shader("shaders/HeldBlock.frag.hlsl" ps_6_0 held_block_frag)
solar_compile_shader("shaders/TerrainFade.comp.hlsl" cs_6_0 terrain_fade)
solar_compile_shader("shaders/TerrainFill.comp.hlsl" cs_6_0 terrain_fill)
solar_compile_shader("shaders/TerrainDistanceX.comp.hlsl" cs_6_0 terrain_distance_x)
solar_compile_shader("shaders/TerrainDistanceY.comp.hlsl" cs_6_0 terrain_distance_y)
solar_compile_shader("shaders/TerrainDistanceZ.comp.hlsl" cs_6_0 terrain_distance_z)

# A custom target is what actually gets built; the custom commands above only run
# when something depends on their output.
add_custom_target(solar_shaders DEPENDS
	"${fullscreen_vert}"
	"${scene_frag}"
	"${scene_detailed_frag}"
	"${beam_frag}"
	"${sun_beam_frag}"
	"${frame_blend}"
	"${present_frag}"
	"${held_block_frag}"
	"${terrain_fade}"
	"${terrain_fill}"
	"${terrain_distance_x}"
	"${terrain_distance_y}"
	"${terrain_distance_z}"
)

# Anything linking the client builds the shaders first.
add_dependencies(solar_client solar_shaders)

# Show the HLSL in the IDE without compiling it as C++.
target_sources(solar_client PRIVATE
	"shaders/Fullscreen.vert.hlsl"
	"shaders/Scene.frag.hlsl"
	"shaders/SceneDetailed.frag.hlsl"
	"shaders/Beam.frag.hlsl"
	"shaders/SunBeam.frag.hlsl"
	"shaders/FrameBlend.frag.hlsl"
	"shaders/Present.frag.hlsl"
	"shaders/HeldBlock.frag.hlsl"
	"shaders/TerrainFade.comp.hlsl"
	"shaders/TerrainFill.comp.hlsl"
	"shaders/TerrainDistanceX.comp.hlsl"
	"shaders/TerrainDistanceY.comp.hlsl"
	"shaders/TerrainDistanceZ.comp.hlsl"
	"shaders/Color.hlsli"
	"shaders/Cutaway.hlsli"
	"shaders/SceneShared.hlsli"
	"shaders/SceneTrace.hlsli"
	"shaders/TerrainDistance.hlsli"
	"shaders/TerrainPass.hlsli"
)
set_source_files_properties(
	"shaders/Fullscreen.vert.hlsl"
	"shaders/Scene.frag.hlsl"
	"shaders/SceneDetailed.frag.hlsl"
	"shaders/Beam.frag.hlsl"
	"shaders/SunBeam.frag.hlsl"
	"shaders/FrameBlend.frag.hlsl"
	"shaders/Present.frag.hlsl"
	"shaders/HeldBlock.frag.hlsl"
	"shaders/TerrainFade.comp.hlsl"
	"shaders/TerrainFill.comp.hlsl"
	"shaders/TerrainDistanceX.comp.hlsl"
	"shaders/TerrainDistanceY.comp.hlsl"
	"shaders/TerrainDistanceZ.comp.hlsl"
	"shaders/Color.hlsli"
	"shaders/Cutaway.hlsli"
	"shaders/SceneShared.hlsli"
	"shaders/SceneTrace.hlsli"
	"shaders/TerrainDistance.hlsli"
	"shaders/TerrainPass.hlsli"
	PROPERTIES HEADER_FILE_ONLY TRUE
)
