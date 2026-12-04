include(../../Donut-Samples/donut/compileshaders.cmake)
include(../../Donut-Samples/examples/rt_bindless/nrd/nrd.cmake)
file(GLOB shaders "*.slang")
file(GLOB sources "*.cpp" "*.h")

include(FetchContent)
FetchContent_Declare(IconFontCppHeaders
    GIT_REPOSITORY https://github.com/juliettef/IconFontCppHeaders.git
    GIT_TAG main
)
FetchContent_MakeAvailable(IconFontCppHeaders)
FetchContent_GetProperties(IconFontCppHeaders)

set(project editor)
set(folder "Examples/Editor")

threshold_compile_shaders_all_platforms(
    TARGET ${project}_shaders
    PROJECT_NAME "Editor"
    CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/shaders.cfg
    FOLDER ${folder}
    OUTPUT_BASE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders/${project}
    SLANG
    SHADERMAKE_OPTIONS "-X -unscoped-enum --matrixRowMajor"
)

add_executable(${project} WIN32 ${sources})
target_link_libraries(${project} threshold_render threshold_app threshold_engine threshold_ecs imgui NRD)
if (DONUT_WITH_JOLT)
    target_link_libraries(${project} Jolt)
    target_compile_definitions(${project} PRIVATE DONUT_WITH_JOLT=1)
endif()

if (MSVC)
    target_link_libraries(${project} dbghelp)
    target_compile_options(${project} PRIVATE /Zi)
    target_link_options(${project} PRIVATE /DEBUG)
endif()
target_include_directories(${project} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../Donut-Samples/examples/rt_bindless ${iconfontcppheaders_SOURCE_DIR})
add_dependencies(${project} ${project}_shaders rt_bindless_shaders)
set_target_properties(${project} PROPERTIES FOLDER ${folder})

if (MSVC)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W3 /MP")
endif()
