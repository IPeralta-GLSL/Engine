find_package(OpenGL REQUIRED)

set(imgui_dir ${CMAKE_CURRENT_SOURCE_DIR}/../../Donut-Samples/donut/thirdparty/imgui)
set(ne_dir ${CMAKE_CURRENT_SOURCE_DIR}/../../Donut-Samples/donut/thirdparty/imgui-node-editor)

add_executable(material_editor
    main.cpp
    ${ne_dir}/imgui_node_editor.cpp
    ${ne_dir}/imgui_node_editor_api.cpp
    ${ne_dir}/imgui_canvas.cpp
    ${ne_dir}/crude_json.cpp
    ${imgui_dir}/backends/imgui_impl_glfw.cpp
    ${imgui_dir}/backends/imgui_impl_opengl3.cpp)

target_include_directories(material_editor PRIVATE
    ${imgui_dir}
    ${imgui_dir}/backends
    ${ne_dir}
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Donut-Samples/donut/thirdparty/stb
    ${CMAKE_CURRENT_SOURCE_DIR}/../../Donut-Samples/donut/include)

target_link_libraries(material_editor imgui glfw OpenGL::GL jsoncpp_static)
target_compile_definitions(material_editor PRIVATE IMGUI_DEFINE_MATH_OPERATORS)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(material_editor PRIVATE -include cstdint)
endif()
set_target_properties(material_editor PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
