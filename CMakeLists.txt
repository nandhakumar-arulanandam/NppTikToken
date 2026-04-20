cmake_minimum_required(VERSION 3.20)
project(NppTikToken LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(NppTikToken SHARED
    src/dllmain.cpp
    src/pluginMain.cpp
    NppTikToken.rc
)

target_include_directories(NppTikToken PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}")

set_target_properties(NppTikToken PROPERTIES
    PREFIX ""
    OUTPUT_NAME "NppTikToken"
)

if(MSVC)
    target_compile_options(NppTikToken PRIVATE /W4 /permissive-)
endif()

target_link_libraries(NppTikToken PRIVATE Shlwapi Comdlg32 Comctl32)
