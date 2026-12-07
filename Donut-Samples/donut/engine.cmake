#
# Copyright (c) 2014-2020, NVIDIA CORPORATION. All rights reserved.
#
# Permission is hereby granted, free of charge, to any person obtaining a
# copy of this software and associated documentation files (the "Software"),
# to deal in the Software without restriction, including without limitation
# the rights to use, copy, modify, merge, publish, distribute, sublicense,
# and/or sell copies of the Software, and to permit persons to whom the
# Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
# THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
# FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
# DEALINGS IN THE SOFTWARE.


file(GLOB threshold_engine_src
    include/donut/engine/*.h
    src/engine/*.cpp
    src/engine/*.c
    src/engine/*.h
)

if (MSVC)
    list (APPEND threshold_engine_src engine.natvis)
endif()

add_library(threshold_engine STATIC EXCLUDE_FROM_ALL ${threshold_engine_src})
target_include_directories(threshold_engine PUBLIC include)

target_link_libraries(threshold_engine threshold_core nvrhi jsoncpp_static stb cgltf ShaderMakeBlob)

add_dependencies(threshold_engine threshold_shaders)

if(WIN32)
    target_compile_definitions(threshold_engine PUBLIC NOMINMAX)
endif()

if (DONUT_WITH_AUDIO)
    target_link_libraries(threshold_engine Xaudio2)
    target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_AUDIO)
endif()

if (DONUT_WITH_TINYEXR)
    target_link_libraries(threshold_engine tinyexr)
    target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_TINYEXR)
endif()

option(DONUT_WITH_LUA "Enable Lua game-logic scripting" ON)
if (DONUT_WITH_LUA)
    find_package(Lua QUIET)
    if (LUA_FOUND)
        target_link_libraries(threshold_engine ${LUA_LIBRARIES})
        target_include_directories(threshold_engine PRIVATE ${LUA_INCLUDE_DIR})
        target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_LUA=1)
    else()
        message(WARNING "Lua not found; scripting disabled")
    endif()
endif()

set_target_properties(threshold_engine PROPERTIES FOLDER Donut)

target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_DX11=$<BOOL:${DONUT_WITH_DX11}>)
target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_DX12=$<BOOL:${DONUT_WITH_DX12}>)
target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_VULKAN=$<BOOL:${DONUT_WITH_VULKAN}>)
target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_STATIC_SHADERS=$<BOOL:${DONUT_WITH_STATIC_SHADERS}>)
target_compile_definitions(threshold_engine PUBLIC DONUT_WITH_AFTERMATH=$<BOOL:${DONUT_WITH_AFTERMATH}>)

if (DONUT_WITH_STATIC_SHADERS)
target_include_directories(threshold_engine PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shaders")
endif()