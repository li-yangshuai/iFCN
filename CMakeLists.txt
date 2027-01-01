cmake_minimum_required(VERSION 3.14.0)
project(FCNX VERSION 0.12.4 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(IFCN_BUILD_LAYOUT_BINDINGS "Build the classical layout Python extension module" OFF)
option(IFCN_BUILD_OGDF_ORDERER "Build the optional OGDF fixed-layer orderer" OFF)
option(IFCN_BUILD_TESTS "Build iFCN regression tests" ON)
option(IFCN_BUILD_ANALYSIS_OUTPUT_TEST "Build the analysis output check without the full test suite" OFF)
option(IFCN_BUILD_TOOLS "Build headless layout, simulation, and diagnostic tools" ON)

option(IFCN_LARGE_CUDA "Build the optional CUDA trial packer for Large 2DDWave" OFF)
if(IFCN_LARGE_CUDA)
    if(CMAKE_VERSION VERSION_LESS 3.18)
        message(FATAL_ERROR "IFCN_LARGE_CUDA requires CMake 3.18 or newer")
    endif()
    if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
        set(CMAKE_CUDA_ARCHITECTURES 80)
    endif()
    enable_language(CUDA)
endif()

# Set paths
set(EXECUTABLE_OUTPUT_PATH ${PROJECT_BINARY_DIR})
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

# Platform specific settings
# Qt, Boost, and Graphviz are discovered from the selected toolchain, including
# Windows builds outside the default MSYS2 installation directory.
if (UNIX)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-W;-Wall;-Wextra;-w>")
endif()

# Boost
set(Boost_USE_MULTITHREADED ON)
find_package(Boost REQUIRED COMPONENTS filesystem program_options OPTIONAL_COMPONENTS charconv)
find_package(PkgConfig REQUIRED)
pkg_check_modules(IFCN_GRAPHVIZ REQUIRED IMPORTED_TARGET libgvc libcgraph)
# Public headers use <graphviz/gvc.h>; pkg-config may advertise the graphviz
# subdirectory itself (notably on Homebrew), so also resolve its parent.
set(IFCN_GRAPHVIZ_HEADER_HINTS ${IFCN_GRAPHVIZ_INCLUDE_DIRS})
foreach(IFCN_GRAPHVIZ_DIRECTORY IN LISTS IFCN_GRAPHVIZ_INCLUDE_DIRS)
    get_filename_component(IFCN_GRAPHVIZ_PARENT "${IFCN_GRAPHVIZ_DIRECTORY}" DIRECTORY)
    list(APPEND IFCN_GRAPHVIZ_HEADER_HINTS "${IFCN_GRAPHVIZ_PARENT}")
endforeach()
find_path(IFCN_GRAPHVIZ_HEADER_ROOT graphviz/gvc.h HINTS ${IFCN_GRAPHVIZ_HEADER_HINTS})
if(NOT IFCN_GRAPHVIZ_HEADER_ROOT)
    message(FATAL_ERROR "Graphviz public headers were not found")
endif()

# Set static library output directory
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

add_subdirectory(src)
if(IFCN_BUILD_TESTS OR IFCN_BUILD_ANALYSIS_OUTPUT_TEST)
    enable_testing()
    add_subdirectory(tests)
endif()

include(src/packaging/Release.cmake)
