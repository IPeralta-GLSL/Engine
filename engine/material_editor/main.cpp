#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#include <backends/imgui_impl_opengl3_loader.h>
#include <GLFW/glfw3.h>
#include <imgui_node_editor.h>

#include <donut/engine/MaterialGraph.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#ifndef GL_STATIC_DRAW
#define GL_STATIC_DRAW 0x88E4
#endif
#ifndef GL_DEPTH_BUFFER_BIT
#define GL_DEPTH_BUFFER_BIT 0x00000100
#endif

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <unordered_map>

#ifndef _WIN32
#include <unistd.h>
#else
#include <windows.h>
#endif

namespace ed = ax::NodeEditor;
using namespace donut;
using namespace donut::engine;

static ed::PinId OutPin(int node, int pin) { return ed::PinId(node * 100 + pin); }
static ed::PinId InPin(int node, int pin) { return ed::PinId(node * 100 + pin + 50); }

static void ApplyTheme()
{
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.f;
    style.FrameRounding = 3.f;
    const ImVec4 bg = ImVec4(0.086f, 0.090f, 0.098f, 1.f);
    const ImVec4 green = ImVec4(0.260f, 0.720f, 0.350f, 1.f);
    const ImVec4 greenDim = ImVec4(0.160f, 0.400f, 0.220f, 1.f);
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = ImVec4(0.92f, 0.93f, 0.94f, 1.f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.52f, 0.54f, 1.f);
    c[ImGuiCol_WindowBg] = bg;
    c[ImGuiCol_ChildBg] = bg;
    c[ImGuiCol_PopupBg] = ImVec4(0.130f, 0.137f, 0.148f, 1.f);
    c[ImGuiCol_Border] = ImVec4(0.22f, 0.24f, 0.26f, 1.f);
    c[ImGuiCol_FrameBg] = ImVec4(0.160f, 0.170f, 0.182f, 1.f);
    c[ImGuiCol_Button] = greenDim;
    c[ImGuiCol_ButtonHovered] = green;
    c[ImGuiCol_ButtonActive] = ImVec4(0.300f, 0.800f, 0.400f, 1.f);
    c[ImGuiCol_Header] = greenDim;
    c[ImGuiCol_HeaderHovered] = green;
    c[ImGuiCol_TitleBgActive] = greenDim;
    c[ImGuiCol_CheckMark] = green;
    c[ImGuiCol_SliderGrab] = greenDim;
    c[ImGuiCol_SliderGrabActive] = green;
}

static std::unordered_map<std::string, GLuint> g_ThumbCache;

static GLuint GetThumb(const std::string& full)
{
    auto it = g_ThumbCache.find(full);
    if (it != g_ThumbCache.end())
        return it->second;
    int w = 0, h = 0, comp = 0;
    unsigned char* data = stbi_load(full.c_str(), &w, &h, &comp, 4);
    if (!data)
    {
        g_ThumbCache[full] = 0;
        return 0;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    stbi_image_free(data);
    g_ThumbCache[full] = tex;
    return tex;
}

static std::filesystem::path ExeDir()
{
#ifndef _WIN32
    return std::filesystem::canonical("/proc/self/exe").parent_path();
#else
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
#endif
}

static int g_Revision = 0;
static int g_LastLiveRev = -1;
static char g_NodeSearch[64] = {};
static bool g_ClosePrompt = false;
static int g_PendingPin = -1;
static std::unordered_map<int, std::pair<ImVec2, ImVec2>> g_NodeRects;

static int AddNode(MaterialGraph& g, MatNodeType type, float x, float y)
{
    MatNode n;
    n.id = g.nextId++;
    n.type = type;
    n.x = x;
    n.y = y;
    if (type == MatNodeType::Output)
        n.color = dm::float4(1.f);
    g.nodes.push_back(n);
    return n.id;
}

static void SaveToFile(const MaterialGraph& g, const std::string& path)
{
    std::ofstream out(path);
    Json::StreamWriterBuilder writer;
    out << Json::writeString(writer, SaveGraph(g));
    out.close();
}

int main(int argc, char** argv)
{
    const std::string path = argc > 1 ? argv[1] : "material.material";
    const std::filesystem::path rootDir = ExeDir().parent_path();
    MaterialGraph graph;
    {
        std::ifstream in(path);
        if (in.good())
        {
            std::stringstream ss;
            ss << in.rdbuf();
            const std::string text = ss.str();
            Json::Value root;
            Json::CharReaderBuilder builder;
            std::string errs;
            std::istringstream iss(text);
            if (Json::parseFromStream(builder, iss, &root, &errs) && root.isObject())
                graph = LoadGraph(root);
        }
    }
    if (graph.nodes.empty())
        AddNode(graph, MatNodeType::Output, 400, 100);

    std::vector<MaterialGraph> undoStack, redoStack;
    auto pushUndo = [&]()
    {
        undoStack.push_back(graph);
        if (undoStack.size() > 64)
            undoStack.erase(undoStack.begin());
        redoStack.clear();
        g_Revision++;
    };
    MaterialGraph editSnapshot;
    bool editing = false;
    auto trackEdit = [&]()
    {
        if (ImGui::IsItemActivated())
        {
            editSnapshot = graph;
            editing = true;
        }
        if (editing && ImGui::IsItemDeactivatedAfterEdit())
        {
            undoStack.push_back(editSnapshot);
            if (undoStack.size() > 64)
                undoStack.erase(undoStack.begin());
            redoStack.clear();
            editing = false;
            g_Revision++;
        }
    };

    struct Clipboard
    {
        std::vector<MatNode> nodes;
        std::vector<MatLink> links;
    };
    Clipboard clipboard;
    auto copyNodes = [&](const std::vector<int>& ids)
    {
        clipboard.nodes.clear();
        clipboard.links.clear();
        for (int id : ids)
            if (const MatNode* n = FindNode(graph, id))
                clipboard.nodes.push_back(*n);
        for (const auto& l : graph.links)
            if (std::find(ids.begin(), ids.end(), l.fromNode) != ids.end() &&
                std::find(ids.begin(), ids.end(), l.toNode) != ids.end())
                clipboard.links.push_back(l);
    };
    auto pasteClipboard = [&](float px, float py)
    {
        if (clipboard.nodes.empty())
            return;
        pushUndo();
        std::unordered_map<int, int> remap;
        const float ox = clipboard.nodes[0].x, oy = clipboard.nodes[0].y;
        for (auto n : clipboard.nodes)
        {
            const int nid = graph.nextId++;
            remap[n.id] = nid;
            n.id = nid;
            n.x = px + (n.x - ox);
            n.y = py + (n.y - oy);
            graph.nodes.push_back(n);
        }
        for (auto l : clipboard.links)
        {
            l.id = graph.nextId++;
            l.fromNode = remap[l.fromNode];
            l.toNode = remap[l.toNode];
            graph.links.push_back(l);
        }
    };
    auto deleteNode = [&](int id)
    {
        pushUndo();
        graph.nodes.erase(std::remove_if(graph.nodes.begin(), graph.nodes.end(),
            [&](const MatNode& n) { return n.id == id; }), graph.nodes.end());
        graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(),
            [&](const MatLink& l) { return l.fromNode == id || l.toNode == id; }), graph.links.end());
    };
    auto disconnectNode = [&](int id)
    {
        pushUndo();
        graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(),
            [&](const MatLink& l) { return l.fromNode == id || l.toNode == id; }), graph.links.end());
    };
    int contextNode = -1;
    bool openNodeCtx = false, openAddCtx = false;

    if (!glfwInit())
    {
        std::fprintf(stderr, "material_editor: glfwInit failed\n");
        return 1;
    }
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_DEPTH_BITS, 24);
    GLFWwindow* window = glfwCreateWindow(1100, 700, ("Material Editor - " + graph.name).c_str(), nullptr, nullptr);
    if (!window)
    {
        std::fprintf(stderr, "material_editor: glfwCreateWindow failed\n");
        glfwTerminate();
        return 1;
    }
    std::fprintf(stderr, "material_editor: window created\n");
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ApplyTheme();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 150");

    ed::Config config;
    config.SettingsFile = nullptr;
    ed::EditorContext* ctx = ed::CreateEditor(&config);
    ed::SetCurrentEditor(ctx);
    ed::Style& st = ed::GetStyle();
    st.PinRadius = 8.f;
    st.PinCorners = 4.f;
    st.NodeRounding = 4.f;
    st.Colors[ed::StyleColor_Bg] = ImVec4(0.086f, 0.090f, 0.098f, 1.f);
    st.Colors[ed::StyleColor_Grid] = ImVec4(0.16f, 0.17f, 0.18f, 0.35f);
    st.Colors[ed::StyleColor_NodeBg] = ImVec4(0.130f, 0.137f, 0.148f, 1.f);
    st.Colors[ed::StyleColor_NodeBorder] = ImVec4(0.22f, 0.24f, 0.26f, 1.f);
    st.Colors[ed::StyleColor_SelNodeBorder] = ImVec4(0.260f, 0.720f, 0.350f, 1.f);
    st.Colors[ed::StyleColor_HovNodeBorder] = ImVec4(0.300f, 0.800f, 0.400f, 1.f);
    st.Colors[ed::StyleColor_PinRect] = ImVec4(0.160f, 0.400f, 0.220f, 1.f);
    st.Colors[ed::StyleColor_PinRectBorder] = ImVec4(0.260f, 0.720f, 0.350f, 1.f);
    st.Colors[ed::StyleColor_HovLinkBorder] = ImVec4(0.300f, 0.800f, 0.400f, 1.f);
    st.Colors[ed::StyleColor_SelLinkBorder] = ImVec4(0.260f, 0.720f, 0.350f, 1.f);
    st.Colors[ed::StyleColor_Flow] = ImVec4(0.260f, 0.720f, 0.350f, 1.f);
    st.Colors[ed::StyleColor_FlowMarker] = ImVec4(0.300f, 0.800f, 0.400f, 1.f);
    ed::SetCurrentEditor(ctx);
    for (const auto& n : graph.nodes)
        ed::SetNodePosition(ed::NodeId(n.id), ImVec2(n.x, n.y));

    while (!glfwWindowShouldClose(window))
    {
        glfwPollEvents();
        if (glfwWindowShouldClose(window) && !g_ClosePrompt)
        {
            g_ClosePrompt = true;
            glfwSetWindowShouldClose(window, 0);
        }
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z) && !undoStack.empty())
        {
            redoStack.push_back(graph);
            graph = undoStack.back();
            undoStack.pop_back();
            for (const auto& n : graph.nodes)
                ed::SetNodePosition(ed::NodeId(n.id), ImVec2(n.x, n.y));
        }
        else if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y) && !redoStack.empty())
        {
            undoStack.push_back(graph);
            graph = redoStack.back();
            redoStack.pop_back();
            for (const auto& n : graph.nodes)
                ed::SetNodePosition(ed::NodeId(n.id), ImVec2(n.x, n.y));
        }

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Material Editor", nullptr,
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::TextDisabled("%s", path.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Save"))
        {
            SaveToFile(graph, path);
            std::remove((path + ".live").c_str());
            g_LastLiveRev = g_Revision;
        }
        ImGui::SameLine();
        if (ImGui::Button("Add Node"))
            ImGui::OpenPopup("AddNodeMenu");
        if (ImGui::BeginPopup("AddNodeMenu"))
        {
            ImGui::PushItemWidth(160);
            ImGui::InputTextWithHint("##search", "Search nodes...", g_NodeSearch, sizeof(g_NodeSearch));
            ImGui::PopItemWidth();
            ImGui::Separator();
            const char* names[] = { "Texture", "Color", "Float", "Math", "Output", "Split", "Combine", "OneMinus", "Clamp" };
            const MatNodeType types[] = { MatNodeType::Texture, MatNodeType::Color, MatNodeType::Float, MatNodeType::Math, MatNodeType::Output, MatNodeType::Split, MatNodeType::Combine, MatNodeType::OneMinus, MatNodeType::Clamp };
            for (int i = 0; i < 9; i++)
            {
                if (g_NodeSearch[0] && !strstr(names[i], g_NodeSearch))
                    continue;
                if (ImGui::MenuItem(names[i]))
                {
                    pushUndo();
                    AddNode(graph, types[i], 100, 100 + i * 60);
                }
            }
            ImGui::EndPopup();
        }
        ImGui::Separator();

        ImGui::BeginChild("PreviewPane", ImVec2(340, 0), true);
        ImGui::TextDisabled("Material preview");
        {
            const MatPBR pv = EvaluatePBR(graph);
            GLuint th = 0;
            if (pv.baseColor.tex && !pv.baseColor.texture.empty())
                th = GetThumb((rootDir / pv.baseColor.texture).generic_string());
            if (th)
                ImGui::Image((ImTextureID)(intptr_t)th, ImVec2(220, 220));
            else
                ImGui::ColorButton("##flat", ImVec4(pv.baseColor.color.x, pv.baseColor.color.y, pv.baseColor.color.z, 1.f),
                    ImGuiColorEditFlags_NoTooltip, ImVec2(220, 220));
            ImGui::Text("rough %.2f  metal %.2f", pv.roughness, pv.metalness);
        }
        ImGui::Separator();
        {
            ed::NodeId sel[1];
            if (ed::GetSelectedNodes(sel, 1) > 0)
            {
                MatNode* sn = nullptr;
                for (auto& nn : graph.nodes)
                    if (nn.id == int(sel[0].Get()))
                        sn = &nn;
                if (sn)
                {
                    ImGui::Text("Node #%d", sn->id);
                    if (sn->type == MatNodeType::Texture)
                    {
                        char buf[512];
                        snprintf(buf, sizeof(buf), "%s", sn->texture.c_str());
                        ImGui::PushItemWidth(-1);
                        if (ImGui::InputText("Path", buf, sizeof(buf)))
                            sn->texture = buf;
                        trackEdit();
                        ImGui::PopItemWidth();
                    }
                    else if (sn->type == MatNodeType::Color)
                    {
                        ImGui::ColorEdit4("Color", &sn->color.x, ImGuiColorEditFlags_AlphaBar);
                        trackEdit();
                    }
                    else if (sn->type == MatNodeType::Float)
                    {
                        ImGui::DragFloat("Value", &sn->value, 0.01f, 0.f, 1.f);
                        trackEdit();
                    }
                    else if (sn->type == MatNodeType::Math)
                    {
                        const char* ops[] = { "Add", "Multiply", "Lerp", "Power" };
                        ImGui::Combo("Op", &sn->op, ops, 4);
                        trackEdit();
                    }
                    else if (sn->type == MatNodeType::Output)
                    {
                        ImGui::ColorEdit3("BaseColor", &sn->defBaseColor.x, ImGuiColorEditFlags_NoInputs);
                        trackEdit();
                        ImGui::DragFloat("Roughness", &sn->defRoughness, 0.01f, 0.f, 1.f);
                        trackEdit();
                        ImGui::DragFloat("Metalness", &sn->defMetalness, 0.01f, 0.f, 1.f);
                        trackEdit();
                        ImGui::ColorEdit3("Emissive", &sn->defEmissive.x, ImGuiColorEditFlags_NoInputs);
                        trackEdit();
                    }
                }
            }
            else
                ImGui::TextDisabled("Select a node to edit");
        }
        ImGui::EndChild();
        ImGui::SameLine();

        ed::Begin("NodeCanvas");
        for (auto& n : graph.nodes)
        {
            ed::BeginNode(ed::NodeId(n.id));
            const char* typeName[] = { "Texture", "Color", "Float", "Math", "Output", "Split", "Combine", "OneMinus", "Clamp" };
            ImGui::Text("%s #%d", typeName[int(n.type)], n.id);
            {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float w = 150.f;
                ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 1), ImVec2(p.x + w, p.y + 1), IM_COL32(60, 255, 120, 120), 1.f);
                ImGui::Dummy(ImVec2(w, 3));
            }
            if (n.type == MatNodeType::Texture)
            {
                ImGui::Text("RGBA");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                if (!n.texture.empty())
                {
                    const GLuint thumb = GetThumb((rootDir / n.texture).generic_string());
                    if (thumb)
                        ImGui::Image((ImTextureID)(intptr_t)thumb, ImVec2(64, 64));
                }
            }
            else if (n.type == MatNodeType::Color)
            {
                ImGui::Text("RGB");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
            }
            else if (n.type == MatNodeType::Float)
            {
                ImGui::Text("Value");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
            }
            else if (n.type == MatNodeType::Math)
            {
                ed::BeginPin(InPin(n.id, 0), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::SameLine();
                ImGui::Text("A");
                ed::BeginPin(InPin(n.id, 1), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::SameLine();
                ImGui::Text("B");
                ImGui::Text("Out");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
            }
            else if (n.type == MatNodeType::Split)
            {
                ed::BeginPin(InPin(n.id, 0), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::SameLine();
                ImGui::Text("RGB");
                ImGui::Text("R");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::Text("G");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 1), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::Text("B");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 2), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
            }
            else if (n.type == MatNodeType::Combine)
            {
                ed::BeginPin(InPin(n.id, 0), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::SameLine();
                ImGui::Text("R");
                ed::BeginPin(InPin(n.id, 1), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::SameLine();
                ImGui::Text("G");
                ed::BeginPin(InPin(n.id, 2), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::SameLine();
                ImGui::Text("B");
                ImGui::Text("RGB");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
            }
            else if (n.type == MatNodeType::OneMinus || n.type == MatNodeType::Clamp)
            {
                ed::BeginPin(InPin(n.id, 0), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                ImGui::SameLine();
                ImGui::Text("X");
                ImGui::Text(n.type == MatNodeType::OneMinus ? "1-X" : "clamp");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
            }
            else if (n.type == MatNodeType::Output)
            {
                const char* ins[] = { "BaseColor", "Roughness", "Metalness", "Normal", "Emissive" };
                for (int i = 0; i < 5; i++)
                {
                    ed::BeginPin(InPin(n.id, i), ed::PinKind::Input);
                    ImGui::Dummy(ImVec2(12, 12));
                    ed::EndPin();
                    ImGui::SameLine();
                    ImGui::Text("%s", ins[i]);
                    bool connected = false;
                    for (const auto& l : graph.links)
                        if (l.toNode == n.id && l.toPin == i)
                            connected = true;
                    if (!connected)
                    {
                        ImGui::SameLine();
                        if (i == 0 || i == 4)
                        {
                            const dm::float4& c = (i == 0) ? n.defBaseColor : n.defEmissive;
                            ImGui::TextDisabled("[%.2f %.2f %.2f]", c.x, c.y, c.z);
                        }
                        else if (i == 1)
                            ImGui::TextDisabled("%.2f", n.defRoughness);
                        else if (i == 2)
                            ImGui::TextDisabled("%.2f", n.defMetalness);
                    }
                }
            }
            ed::EndNode();
            const ImVec2 pos = ed::GetNodePosition(ed::NodeId(n.id));
            n.x = pos.x;
            n.y = pos.y;
        }
        for (const auto& l : graph.links)
            ed::Link(ed::LinkId(l.id), OutPin(l.fromNode, l.fromPin), InPin(l.toNode, l.toPin), ImVec4(0.260f, 0.720f, 0.350f, 1.f), 2.f);

        if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C))
        {
            std::vector<int> ids;
            const ed::NodeId hov = ed::GetHoveredNode();
            if (hov.Get())
                ids.push_back(int(hov.Get()));
            else
            {
                ed::NodeId sel[64];
                const int n = ed::GetSelectedNodes(sel, 64);
                for (int i = 0; i < n; i++)
                    ids.push_back(int(sel[i].Get()));
            }
            if (!ids.empty())
                copyNodes(ids);
        }
        else if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V))
        {
            const ImVec2 mp = ed::ScreenToCanvas(ImGui::GetIO().MousePos);
            pasteClipboard(mp.x, mp.y);
        }
        const ImVec2 rclick = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Right];
        const float rdx = ImGui::GetIO().MousePos.x - rclick.x;
        const float rdy = ImGui::GetIO().MousePos.y - rclick.y;
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && (rdx * rdx + rdy * rdy) < 25.f)
        {
            const ed::LinkId hovLink = ed::GetHoveredLink();
            const ed::NodeId hov = ed::GetHoveredNode();
            if (hovLink.Get())
            {
                pushUndo();
                graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(),
                    [&](const MatLink& l) { return l.id == int(hovLink.Get()); }), graph.links.end());
            }
            else if (hov.Get())
            {
                contextNode = int(hov.Get());
                openNodeCtx = true;
            }
            else
                openAddCtx = true;
        }

        ed::PinId startId = 0, endId = 0;
        if (ed::QueryNewLink(&startId, &endId))
        {
            int s = int(startId.Get());
            int e = int(endId.Get());
            if (s % 100 >= 50 && e % 100 < 50)
                std::swap(s, e);
            const int fn = s / 100, fp = s % 100, tn = e / 100, tp = (e % 100) - 50;
            if (s % 100 < 50 && e % 100 >= 50 && fn != tn)
            {
                pushUndo();
                graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(),
                    [&](const MatLink& l) { return l.toNode == tn && l.toPin == tp; }), graph.links.end());
                MatLink l;
                l.id = graph.nextId++;
                l.fromNode = fn;
                l.fromPin = fp;
                l.toNode = tn;
                l.toPin = tp;
                graph.links.push_back(l);
                ed::AcceptNewItem();
            }
            else
                ed::RejectNewItem();
        }
        ed::LinkId deletedLink = 0;
        if (ed::QueryDeletedLink(&deletedLink))
        {
            pushUndo();
            graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(),
                [&](const MatLink& l) { return l.id == int(deletedLink.Get()); }), graph.links.end());
            ed::AcceptNewItem();
        }
        ed::NodeId deletedNode = 0;
        if (ed::QueryDeletedNode(&deletedNode))
        {
            pushUndo();
            const int id = int(deletedNode.Get());
            graph.nodes.erase(std::remove_if(graph.nodes.begin(), graph.nodes.end(),
                [&](const MatNode& n) { return n.id == id; }), graph.nodes.end());
            graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(),
                [&](const MatLink& l) { return l.fromNode == id || l.toNode == id; }), graph.links.end());
            ed::AcceptNewItem();
        }
        ed::End();

        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            const ed::PinId hp = ed::GetHoveredPin();
            if (hp.Get())
            {
                const int p = int(hp.Get());
                if (g_PendingPin < 0)
                    g_PendingPin = p;
                else if ((g_PendingPin % 100 < 50) != (p % 100 < 50))
                {
                    const int out = (g_PendingPin % 100 < 50) ? g_PendingPin : p;
                    const int in = (g_PendingPin % 100 < 50) ? p : g_PendingPin;
                    const int fn = out / 100, fp = out % 100, tn = in / 100, tp = (in % 100) - 50;
                    if (fn != tn)
                    {
                        pushUndo();
                        graph.links.erase(std::remove_if(graph.links.begin(), graph.links.end(),
                            [&](const MatLink& l) { return l.toNode == tn && l.toPin == tp; }), graph.links.end());
                        MatLink l;
                        l.id = graph.nextId++;
                        l.fromNode = fn;
                        l.fromPin = fp;
                        l.toNode = tn;
                        l.toPin = tp;
                        graph.links.push_back(l);
                    }
                    g_PendingPin = -1;
                }
                else
                    g_PendingPin = p;
            }
            else
                g_PendingPin = -1;
        }
        if (g_PendingPin >= 0)
            ImGui::TextDisabled("Click an %s pin to connect (Esc cancels)", (g_PendingPin % 100 < 50) ? "input" : "output");
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            g_PendingPin = -1;

        if (openAddCtx)
        {
            ImGui::SetNextWindowPos(ImGui::GetIO().MousePos, ImGuiCond_Appearing);
            ImGui::OpenPopup("AddNodeMenu");
            openAddCtx = false;
        }
        if (openNodeCtx)
        {
            ImGui::SetNextWindowPos(ImGui::GetIO().MousePos, ImGuiCond_Appearing);
            ImGui::OpenPopup("NodeContext");
            openNodeCtx = false;
        }
        if (ImGui::BeginPopup("NodeContext"))
        {
            if (ImGui::MenuItem("Copy"))
                copyNodes({ contextNode });
            if (ImGui::MenuItem("Duplicate"))
            {
                copyNodes({ contextNode });
                if (const MatNode* n = FindNode(graph, contextNode))
                    pasteClipboard(n->x + 40, n->y + 40);
            }
            if (ImGui::MenuItem("Disconnect All"))
                disconnectNode(contextNode);
            if (ImGui::MenuItem("Delete"))
                deleteNode(contextNode);
            ImGui::EndPopup();
        }

        const MatPBR p = EvaluatePBR(graph);
        ImGui::Separator();
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 cur = ImGui::GetCursorScreenPos();
            const ImVec2 c(cur.x + 28.f, cur.y + 28.f);
            const float r = 24.f;
            const ImVec4 base(p.baseColor.color.x, p.baseColor.color.y, p.baseColor.color.z, 1.f);
            dl->AddCircleFilled(c, r, ImGui::ColorConvertFloat4ToU32(base), 48);
            const float hl = (1.f - p.roughness) * 0.7f;
            const ImVec4 hi(base.x + (1.f - base.x) * hl, base.y + (1.f - base.y) * hl, base.z + (1.f - base.z) * hl, 0.85f);
            dl->AddCircleFilled(ImVec2(c.x - r * 0.35f, c.y - r * 0.35f), r * 0.45f, ImGui::ColorConvertFloat4ToU32(hi), 32);
            dl->AddCircle(c, r + 2.f, IM_COL32(60, 255, 120, 255), 48, 2.f);
            ImGui::Dummy(ImVec2(56, 56));
            ImGui::SameLine();
            ImGui::Text("rough %.2f  metal %.2f  %s", p.roughness, p.metalness, p.baseColor.tex ? p.baseColor.texture.c_str() : "(constant)");
        }
        ImGui::End();

        if (g_ClosePrompt)
            ImGui::OpenPopup("Unsaved changes");
        if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text("Keep changes to this material?");
            if (ImGui::Button("Keep", ImVec2(120, 0)))
            {
                SaveToFile(graph, path);
                std::remove((path + ".live").c_str());
                g_ClosePrompt = false;
                glfwSetWindowShouldClose(window, 1);
            }
            ImGui::SameLine();
            if (ImGui::Button("Discard", ImVec2(120, 0)))
            {
                std::remove((path + ".live").c_str());
                g_ClosePrompt = false;
                glfwSetWindowShouldClose(window, 1);
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120, 0)))
                g_ClosePrompt = false;
            ImGui::EndPopup();
        }
        if (g_Revision != g_LastLiveRev)
        {
            SaveToFile(graph, path + ".live");
            g_LastLiveRev = g_Revision;
        }

        ImGui::Render();
        int w, h;
        glfwGetFramebufferSize(window, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.086f, 0.090f, 0.098f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    std::remove((path + ".live").c_str());
    ed::DestroyEditor(ctx);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
