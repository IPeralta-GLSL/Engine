#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#include <backends/imgui_impl_opengl3_loader.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#else
#include <windows.h>
#endif

namespace fs = std::filesystem;

static fs::path ExeDir()
{
#ifndef _WIN32
    return fs::canonical("/proc/self/exe").parent_path();
#else
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return fs::path(buf).parent_path();
#endif
}

static fs::path Workspace()
{
    return ExeDir().parent_path().parent_path().parent_path() / "ThresholdProjects";
}

static std::vector<fs::path> LoadRecent(const fs::path& ws)
{
    std::vector<fs::path> out;
    std::ifstream in(ws / ".threshold_recent");
    std::string line;
    while (std::getline(in, line))
        if (!line.empty())
            out.push_back(line);
    return out;
}

static void SaveRecent(const fs::path& ws, const std::vector<fs::path>& recent)
{
    std::error_code ec;
    fs::create_directories(ws, ec);
    std::ofstream out(ws / ".threshold_recent");
    for (const auto& p : recent)
        out << p.generic_string() << "\n";
}

static void ApplyTheme()
{
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.f;
    style.FrameRounding = 3.f;
    style.GrabRounding = 2.f;
    style.TabRounding = 3.f;
    style.ScrollbarRounding = 3.f;
    style.WindowBorderSize = 1.f;
    style.FrameBorderSize = 0.f;

    const ImVec4 bg = ImVec4(0.086f, 0.090f, 0.098f, 1.f);
    const ImVec4 bgLight = ImVec4(0.130f, 0.137f, 0.148f, 1.f);
    const ImVec4 frame = ImVec4(0.160f, 0.170f, 0.182f, 1.f);
    const ImVec4 green = ImVec4(0.260f, 0.720f, 0.350f, 1.f);
    const ImVec4 greenDim = ImVec4(0.160f, 0.400f, 0.220f, 1.f);
    const ImVec4 greenHover = ImVec4(0.300f, 0.800f, 0.400f, 1.f);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text] = ImVec4(0.92f, 0.93f, 0.94f, 1.f);
    colors[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.52f, 0.54f, 1.f);
    colors[ImGuiCol_WindowBg] = bg;
    colors[ImGuiCol_ChildBg] = bg;
    colors[ImGuiCol_PopupBg] = bgLight;
    colors[ImGuiCol_Border] = ImVec4(0.22f, 0.24f, 0.26f, 1.f);
    colors[ImGuiCol_FrameBg] = frame;
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.22f, 0.24f, 0.26f, 1.f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.26f, 0.29f, 0.31f, 1.f);
    colors[ImGuiCol_TitleBg] = ImVec4(0.07f, 0.075f, 0.08f, 1.f);
    colors[ImGuiCol_TitleBgActive] = greenDim;
    colors[ImGuiCol_TitleBgCollapsed] = bg;
    colors[ImGuiCol_MenuBarBg] = bg;
    colors[ImGuiCol_ScrollbarBg] = bg;
    colors[ImGuiCol_ScrollbarGrab] = frame;
    colors[ImGuiCol_ScrollbarGrabHovered] = greenDim;
    colors[ImGuiCol_ScrollbarGrabActive] = green;
    colors[ImGuiCol_CheckMark] = green;
    colors[ImGuiCol_SliderGrab] = greenDim;
    colors[ImGuiCol_SliderGrabActive] = green;
    colors[ImGuiCol_Button] = greenDim;
    colors[ImGuiCol_ButtonHovered] = green;
    colors[ImGuiCol_ButtonActive] = greenHover;
    colors[ImGuiCol_Header] = greenDim;
    colors[ImGuiCol_HeaderHovered] = green;
    colors[ImGuiCol_HeaderActive] = greenHover;
    colors[ImGuiCol_Separator] = ImVec4(0.22f, 0.24f, 0.26f, 1.f);
    colors[ImGuiCol_SeparatorHovered] = green;
    colors[ImGuiCol_SeparatorActive] = green;
    colors[ImGuiCol_ResizeGrip] = greenDim;
    colors[ImGuiCol_ResizeGripHovered] = green;
    colors[ImGuiCol_ResizeGripActive] = greenHover;
    colors[ImGuiCol_Tab] = greenDim;
    colors[ImGuiCol_TabHovered] = green;
    colors[ImGuiCol_TabSelected] = green;
    colors[ImGuiCol_TabSelectedOverline] = greenHover;
    colors[ImGuiCol_TabDimmed] = bg;
    colors[ImGuiCol_TabDimmedSelected] = greenDim;
    colors[ImGuiCol_DockingPreview] = green;
    colors[ImGuiCol_DockingEmptyBg] = bg;
    colors[ImGuiCol_PlotLines] = green;
    colors[ImGuiCol_PlotHistogram] = green;
    colors[ImGuiCol_TextSelectedBg] = ImVec4(green.x, green.y, green.z, 0.35f);
    colors[ImGuiCol_DragDropTarget] = green;
    colors[ImGuiCol_NavHighlight] = green;
}

static void LaunchEditor(const fs::path& project)
{
    const std::string exe = (ExeDir() / "editor").generic_string();
#ifndef _WIN32
    setenv("THRESHOLD_LAUNCHED", "1", 1);
    if (!project.empty())
        setenv("THRESHOLD_PROJECT", project.generic_string().c_str(), 1);
    else
        unsetenv("THRESHOLD_PROJECT");
    execl(exe.c_str(), exe.c_str(), nullptr);
#else
    _putenv_s("THRESHOLD_LAUNCHED", "1");
    if (!project.empty())
        _putenv_s("THRESHOLD_PROJECT", project.generic_string().c_str());
    else
        _putenv_s("THRESHOLD_PROJECT", "");
    _execl(exe.c_str(), exe.c_str(), nullptr);
#endif
    std::fprintf(stderr, "Failed to launch editor: %s\n", exe.c_str());
    std::exit(1);
}

static void CreateProject(const fs::path& ws, const std::string& name)
{
    const fs::path root = ws / name;
    std::error_code ec;
    fs::create_directories(root / "stages", ec);
    fs::create_directories(root / "scripts", ec);
    fs::create_directories(root / "assets", ec);
    fs::create_directories(root / "archtypes", ec);
    std::ofstream out(root / "project.json");
    out << "{\n  \"name\": \"" << name << "\"\n}\n";
    out.close();
    const std::string cmd = "git init \"" + root.generic_string() + "\"";
    std::system(cmd.c_str());
    LaunchEditor(root);
}

int main()
{
    if (!glfwInit())
        return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    GLFWwindow* window = glfwCreateWindow(560, 480, "Threshold Project Manager", nullptr, nullptr);
    if (!window)
    {
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ApplyTheme();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 150");

    const fs::path ws = Workspace();
    std::error_code ec;
    fs::create_directories(ws, ec);
    std::vector<fs::path> recent = LoadRecent(ws);
    fs::path browse = ws;
    char newName[128] = {};
    bool showNew = false;

    while (!glfwWindowShouldClose(window))
    {
        glfwPollEvents();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Threshold Project Manager", nullptr,
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar);
        ImGui::TextDisabled("Workspace: %s", ws.generic_string().c_str());
        ImGui::Separator();
        if (ImGui::Button("New Project...", ImVec2(-1, 0)))
            showNew = true;
        if (ImGui::Button("Open Project...", ImVec2(-1, 0)))
            browse = ws;
        ImGui::Separator();
        ImGui::TextDisabled("Recent");
        ImGui::BeginChild("Recent", ImVec2(0, 150), true);
        if (recent.empty())
            ImGui::TextDisabled("No recent projects.");
        for (const auto& p : recent)
        {
            if (ImGui::Selectable(p.filename().generic_string().c_str()))
            {
                if (fs::exists(p / "project.json"))
                    LaunchEditor(p);
            }
        }
        ImGui::EndChild();
        ImGui::Separator();
        ImGui::TextDisabled("Browse: %s", browse.generic_string().c_str());
        ImGui::BeginChild("Browse", ImVec2(0, 120), true);
        if (browse.has_parent_path() && browse != ws)
            if (ImGui::Selectable(".."))
                browse = browse.parent_path();
        for (const auto& entry : fs::directory_iterator(browse, ec))
        {
            if (!entry.is_directory())
                continue;
            const bool isProj = fs::exists(entry.path() / "project.json", ec);
            const std::string label = (isProj ? "[proj] " : "[dir] ") + entry.path().filename().generic_string();
            if (ImGui::Selectable(label.c_str()))
            {
                if (isProj)
                    LaunchEditor(entry.path());
                else
                    browse = entry.path();
            }
        }
        ImGui::EndChild();
        if (ImGui::Button("Continue without project", ImVec2(-1, 0)))
            LaunchEditor({});
        ImGui::End();

        if (showNew)
        {
            ImGui::OpenPopup("New Project");
            showNew = false;
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("New Project", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::InputText("Name", newName, sizeof(newName));
            if (ImGui::Button("Create", ImVec2(120, 0)) && newName[0])
            {
                recent.insert(recent.begin(), ws / newName);
                SaveRecent(ws, recent);
                CreateProject(ws, newName);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120, 0)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        ImGui::Render();
        int w, h;
        glfwGetFramebufferSize(window, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.08f, 0.09f, 0.10f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
