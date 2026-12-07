find_package(OpenGL REQUIRED)

set(imgui_dir ${CMAKE_CURRENT_SOURCE_DIR}/../../Donut-Samples/donut/thirdparty/imgui)

add_executable(project_manager
    main.cpp
    ${imgui_dir}/backends/imgui_impl_glfw.cpp
    ${imgui_dir}/backends/imgui_impl_opengl3.cpp)

target_include_directories(project_manager PRIVATE ${imgui_dir} ${imgui_dir}/backends)
target_link_libraries(project_manager imgui glfw OpenGL::GL)
set_target_properties(project_manager PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY})
