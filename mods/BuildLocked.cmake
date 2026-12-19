# Builds the modules, waiting for any other build of them to finish first.
# Run as: cmake -DBUILD_DIR=<module build folder> -P BuildLocked.cmake
#
# Both the main build and a running game build modules, and two Ninja builds in one folder
# fight over the same files and fail. Everything that builds modules goes through here instead

if(NOT BUILD_DIR)
    message(FATAL_ERROR "BuildLocked.cmake needs -DBUILD_DIR=<module build folder>")
endif()

# Released when this script exits, however it exits
file(LOCK "${BUILD_DIR}/build.lock" GUARD PROCESS TIMEOUT 600)

execute_process(
    COMMAND "${CMAKE_COMMAND}" --build "${BUILD_DIR}"
    RESULT_VARIABLE result
)

if(NOT result EQUAL 0)
    message(FATAL_ERROR "Module build failed")
endif()
