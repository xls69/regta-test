# Android entry point for the re3 build.
#
# Declares the prebuilt native libraries that ship in vendor/ (SDL2, OpenAL, mpg123)
# under the target names the game's own CMake expects to find, then pulls in the game.

cmake_minimum_required(VERSION 3.22.1 FATAL_ERROR)

project(re3_android
        VERSION 0.0.1
        LANGUAGES C CXX
        DESCRIPTION "GTA III reversed"
)

get_filename_component(RE3_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}" ABSOLUTE)
set(RE3_GAME_DIR "${RE3_ROOT_DIR}/../../../")
message(STATUS "re3: game source directory: ${RE3_GAME_DIR}")

# SDL2
add_library(SDL2::SDL2 SHARED IMPORTED)
set_target_properties(SDL2::SDL2 PROPERTIES
    IMPORTED_LOCATION "${RE3_GAME_DIR}/vendor/sdl2/libs/Android/${ANDROID_ABI}/libSDL2.so"
    INTERFACE_INCLUDE_DIRECTORIES "${RE3_GAME_DIR}/vendor/sdl2/include"
)

# OpenAL
add_library(OpenAL::OpenAL SHARED IMPORTED)
set_target_properties(OpenAL::OpenAL PROPERTIES
    IMPORTED_LOCATION "${RE3_GAME_DIR}/vendor/openal-soft/libs/Android/${ANDROID_ABI}/libopenal.so"
    INTERFACE_INCLUDE_DIRECTORIES "${RE3_GAME_DIR}/vendor/openal-soft/include"
)

# mpg123
add_library(MPG123::libmpg123 SHARED IMPORTED)
set_target_properties(MPG123::libmpg123 PROPERTIES
    IMPORTED_LOCATION "${RE3_GAME_DIR}/vendor/mpg123/lib/Android/${ANDROID_ABI}/libmpg123.so"
    INTERFACE_INCLUDE_DIRECTORIES "${RE3_GAME_DIR}/vendor/mpg123/include"
)

if(NOT EXISTS "${RE3_GAME_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "re3: game sources not found at ${RE3_GAME_DIR}")
endif()

set(RE3_AUDIO "OAL" CACHE STRING "Audio" FORCE)
set(RE3_VENDORED_LIBRW ON CACHE BOOL "Use vendored librw" FORCE)
set(RE3_INSTALL OFF CACHE BOOL "Install" FORCE)

add_subdirectory(${RE3_GAME_DIR} ${CMAKE_BINARY_DIR}/game_build)

# System.loadLibrary("re3") looks for libre3.so; the game target is already called re3.
set_target_properties(re3 PROPERTIES LIBRARY_OUTPUT_NAME re3)
