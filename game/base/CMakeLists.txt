# The game itself, built as modules against the same interface any mod gets
solar_add_module(worldgen
    "worldgen/WorldGen.cpp"
    "worldgen/Garage.cpp"
    "worldgen/Land.cpp"
    "worldgen/Noise.cpp"
    "worldgen/Structure.cpp"
    "worldgen/TestHouse.cpp"
    "worldgen/Trails.cpp"
    "worldgen/Underground.cpp"
)
solar_add_module(scenery "scenery/Scenery.cpp")
solar_add_module(player "player/Player.cpp" "player/Building.cpp")
solar_add_module(commands "commands/Commands.cpp")
