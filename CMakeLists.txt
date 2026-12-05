cmake_minimum_required(VERSION 3.21)
project(GameScalerDX9_x86 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "Build this project with Visual Studio 2022 / MSVC on Windows.")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "This target must be built as Win32 (x86), not x64.")
endif()

add_library(d3d9 SHARED
    src/d3d9_proxy.cpp
    src/d3d9_proxy.def
)

target_compile_features(d3d9 PRIVATE cxx_std_17)
target_compile_definitions(d3d9 PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    _CRT_SECURE_NO_WARNINGS
    WINVER=0x0601
    _WIN32_WINNT=0x0601
)
target_compile_options(d3d9 PRIVATE /W4 /EHsc /permissive- /O2)

# Intentionally do NOT link d3d9.lib: the proxy loads the real system d3d9.dll
# from the Windows system directory at runtime, avoiding self-loading recursion.
# d3dcompiler is part of the Windows SDK and D3DCompile compiles the PS 3.0 shader.
target_link_libraries(d3d9 PRIVATE d3dcompiler)

set_target_properties(d3d9 PROPERTIES
    OUTPUT_NAME "d3d9"
    PREFIX ""
    SUFFIX ".dll"
)
