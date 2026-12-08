cmake_minimum_required(VERSION 3.20)
project(DeskLinkServer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(DeskLinkServer WIN32 main.cpp)

target_compile_definitions(DeskLinkServer PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

if(MSVC)
    target_compile_options(DeskLinkServer PRIVATE /W4 /WX /permissive-)
endif()

target_link_libraries(DeskLinkServer PRIVATE d3d11 dxgi mf mfplat mfuuid wmcodecdspuuid ws2_32)
