# Links the engine and nothing of the client, so a server that came to need a window or the GPU would not build
add_executable(server source/main.cpp)

target_link_libraries(server PRIVATE solar::engine solar::warnings)

add_dependencies(server game_files game_modules runtime_dlls)
