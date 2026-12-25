cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(LineArt VERSION 1.1.0)

add_library(${PROJECT_NAME} SHARED src/main.cpp src/lineart.cpp src/image.cpp)
# the engine is plain C++: keep game (and Windows) headers out of it
set_source_files_properties(src/lineart.cpp src/image.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "GEODE_SDK is not set. Run: geode sdk install")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)
setup_geode_mod(${PROJECT_NAME})
