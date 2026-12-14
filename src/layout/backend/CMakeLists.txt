cmake_minimum_required(VERSION 3.14)
project(ifcn_layout_backend)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

# A native Windows Python from the registry is not ABI compatible with MSYS2.
# Build bindings against the same UCRT interpreter we ship in the installer.
if(MINGW AND IFCN_BUNDLE_WINDOWS_RUNTIME)
    get_filename_component(_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_prefix "${_bin}" DIRECTORY)
    set(Python3_FIND_REGISTRY NEVER)
    set(Python3_EXECUTABLE "${_bin}/python.exe")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" -c
            "import sys; print('%d.%d' % sys.version_info[:2])"
        OUTPUT_VARIABLE _py_version OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _py_status)
    set(Python3_INCLUDE_DIR "${_prefix}/include/python${_py_version}")
    set(Python3_LIBRARY "${_prefix}/lib/libpython${_py_version}.dll.a")
    if(NOT _py_status EQUAL 0 OR NOT EXISTS "${Python3_INCLUDE_DIR}/Python.h"
            OR NOT EXISTS "${Python3_LIBRARY}")
        message(FATAL_ERROR "Missing matching MSYS2 Python development files under ${_prefix}")
    endif()
endif()
find_package(Python3 COMPONENTS Interpreter Development REQUIRED)
find_package(pybind11 CONFIG REQUIRED)

add_library(layout_parse STATIC
    src/parse/Parse.cpp
)
target_include_directories(layout_parse PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../..
    ${CMAKE_CURRENT_SOURCE_DIR}/src/parse
    ${CMAKE_CURRENT_SOURCE_DIR}/src/chessboard
)
set_target_properties(layout_parse PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(layout_chessboard STATIC
    src/chessboard/MapPhaseAStar.cpp
    src/chessboard/RightDownAStar.cpp
)
target_include_directories(layout_chessboard PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/chessboard
    ${CMAKE_CURRENT_SOURCE_DIR}/src/parse
)
set_target_properties(layout_chessboard PROPERTIES POSITION_INDEPENDENT_CODE ON)

pybind11_add_module(iFCN_Lab
    lib/bindings/ifcn_bindings.cpp
)
target_include_directories(iFCN_Lab PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/parse
    ${CMAKE_CURRENT_SOURCE_DIR}/src/chessboard
)
target_link_libraries(iFCN_Lab PRIVATE
    layout_parse
    layout_chessboard
    Python3::Python
)

set_target_properties(iFCN_Lab PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/python/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/python/lib"
)
