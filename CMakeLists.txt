cmake_minimum_required(VERSION 3.16)
project(BeeTracker CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/third_party/imgui)

add_library(BeeTracker SHARED
    src/main.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
)
target_include_directories(BeeTracker PRIVATE include src ${IMGUI_DIR})
target_compile_definitions(BeeTracker PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
set_target_properties(BeeTracker PROPERTIES PREFIX "")

if(MSVC)
    target_compile_options(BeeTracker PRIVATE /utf-8 /W3)
    set_property(TARGET BeeTracker PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
else()
    target_link_options(BeeTracker PRIVATE -static -static-libgcc -static-libstdc++)
endif()
