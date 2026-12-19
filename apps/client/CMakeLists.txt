add_executable(client source/main.cpp)

target_link_libraries(client PRIVATE solar::engine solar::warnings)

# Dev tools are linked per executable rather than compiled into the engine
# There might be a "studio" executable in the future which will want devtools
target_link_libraries(client PRIVATE $<$<NOT:$<CONFIG:Shipping>>:solar::devtools>)

# Defined as 1/0 rather than defined/undefined so a misspelling in an #if is an actual warning
target_compile_definitions(client PRIVATE SOLAR_DEBUG_TOOLS_ENABLED=$<IF:$<CONFIG:Shipping>,0,1>)

add_dependencies(client game_assets game_modules)

# Windows finds a DLL beside the executable, and Wasmtime's arrives in the build folder rather than
# being built into it like SDL3.dll. Copied only when the client relinks, and only if it differs
if(WIN32)
	add_custom_command(TARGET client POST_BUILD
		COMMAND "${CMAKE_COMMAND}" -E copy_if_different $<TARGET_RUNTIME_DLLS:client> $<TARGET_FILE_DIR:client>
		COMMAND_EXPAND_LISTS
	)
endif()
