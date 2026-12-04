#
# Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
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


include(../compileshaders.cmake)

file(GLOB threshold_shaders
	"*.slang"
	"passes/*.slang"
	"../include/donut/shaders/*.hlsli"
	"../include/donut/shaders/*.h"
)

if(DONUT_SHADERS_OUTPUT_DIR AND NOT DONUT_WITH_STATIC_SHADERS)
	set(output_base ${DONUT_SHADERS_OUTPUT_DIR})
else()
	set(output_base ${CMAKE_CURRENT_BINARY_DIR}/compiled_shaders)
endif()

if(DONUT_WITH_STATIC_SHADERS)
	set(output_format "HEADER")
else()
	set(output_format "BINARY")
endif()

# List all outputs of the shader compile target to ensure proper rebuilds when using Ninja
set(byproducts 
	blit_ps
	fullscreen_vs
	ies_profile_cs
	imgui_pixel
	imgui_vertex
	rect_vs
	sharpen_ps
	skinning_cs
	passes/bloom_ps
	passes/cubemap_gs
	passes/deferred_lighting_cs
	passes/depth_ps
	passes/depth_vs
	passes/dlss_exposure_cs
	passes/environment_map_ps
	passes/exposure_cs
	passes/forward_ps
	passes/forward_vs
	passes/gbuffer_ps
	passes/gbuffer_vs
	passes/manipulator_vs_main
	passes/manipulator_gs_main
	passes/manipulator_ps_main
	passes/manipulator_scan_cs
	passes/histogram_cs
	passes/joints_main_ps
	passes/joints_main_vs
	passes/light_probe_cubemap_gs
	passes/light_probe_diffuse_probe_ps
	passes/light_probe_environment_brdf_ps
	passes/light_probe_mip_ps
	passes/light_probe_specular_probe_ps
	passes/material_id_ps
	passes/mipmapgen_cs
	passes/motion_vectors_ps
	passes/pixel_readback_cs
	passes/sky_ps
	passes/ssao_blur_cs
	passes/ssao_compute_cs
	passes/ssao_deinterleave_cs
	passes/taa_cs
	passes/tonemapping_ps
)

if(DONUT_WITH_AFTERMATH OR DONUT_EMBED_SHADER_PDBS)
    set(shadermake_options --embedPDB)
endif()

set(shadermake_options "${shadermake_options} -X -unscoped-enum --matrixRowMajor")

threshold_compile_shaders_all_platforms(
	TARGET threshold_shaders
	PROJECT_NAME "Donut"
	CONFIG ${CMAKE_CURRENT_LIST_DIR}/DonutShaders.cfg
	FOLDER Donut
	OUTPUT_BASE ${output_base}
	OUTPUT_FORMAT ${output_format}
	SOURCES ${threshold_shaders}
	BYPRODUCTS_NO_EXT ${byproducts}
    SHADERMAKE_OPTIONS ${shadermake_options}
    SLANG
)

file(GLOB fsr3_pass_shaders "fsr3/passes/*.hlsl")
file(GLOB_RECURSE fsr3_headers "fsr3/FidelityFX/*.h")

option(DONUT_WITH_FSR3_SHADERS "Build FSR3 shaders" ON)
if (DONUT_WITH_FSR3_SHADERS)
threshold_compile_shaders(
    TARGET threshold_fsr3_shaders
    PROJECT_NAME "FSR3"
    CONFIG ${CMAKE_CURRENT_LIST_DIR}/fsr3/shaders.cfg
    SOURCES ${fsr3_pass_shaders} ${fsr3_headers}
    FOLDER "Donut/FSR3"
    INCLUDES ${CMAKE_CURRENT_LIST_DIR}/fsr3/FidelityFX/upscalers/fsr3/include/gpu
    IGNORE_INCLUDES ffx_core_glsl.h
    DXIL ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders/fsr3/dxil
    SPIRV_DXC ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders/fsr3/spirv
    SHADERMAKE_OPTIONS "--matrixRowMajor -D FFX_GPU=1 -D FFX_HLSL=1 -D FFX_HLSL_SM=62 -D FFX_HALF=0 -D FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT=1 -D FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS=1 -D FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH=1 -D FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING=0"
)
add_custom_command(TARGET threshold_fsr3_shaders POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders/fsr3/spirv/passes ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders/fsr3/spirv
)
endif()
