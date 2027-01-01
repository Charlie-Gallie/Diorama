add_library(solar_devtools STATIC
	"source/ConsoleWindow.cpp"
	"source/DebugPanel.cpp"
	"source/DevTools.cpp"
	"source/KeepOnScreen.cpp"
	"source/Performance.cpp"
)
add_library(solar::devtools ALIAS solar_devtools)

target_include_directories(solar_devtools PUBLIC include)

# Consumers of devtools inevitably use the client's types too.
target_link_libraries(solar_devtools PUBLIC solar::client)
target_link_libraries(solar_devtools PRIVATE solar::warnings)

# ImGui is how the panels are drawn, but that is an implementation detail so devtools
# own headers must not expose it
target_link_libraries(solar_devtools PRIVATE imgui)
