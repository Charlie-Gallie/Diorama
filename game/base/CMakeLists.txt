# The game itself, built as modules against the same interface any mod gets

# Each package's modules land in a folder of its own, so two packages can use the same module name
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/base")

add_executable(sponge "sponge/Sponge.cpp")
target_link_libraries(sponge PRIVATE solar_module)
