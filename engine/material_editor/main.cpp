#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#include <backends/imgui_impl_opengl3_loader.h>
#include <GLFW/glfw3.h>
#include <imgui_node_editor.h>

#include <donut/engine/MaterialGraph.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#else
#include <windows.h>
#endif

using namespace donut;
using namespace donut::engine;
namespace ed = ax::NodeEditor;

static MaterialGraph g_Graph;
static MatPBR g_PBR;
static int g_Revision = 0;
static int g_LastLiveRev = -1;
static MaterialGraph g_Committed;
static int g_CommittedRev = 0;
static std::vector<MaterialGraph> g_Undo, g_Redo;
static std::unordered_set<int> g_KnownNodes;
static bool g_MoveActive = false;
static bool g_OpenAddMenu = false;
static ImVec2 g_MenuPos;
static int g_CtxNode = -1;
static int g_CtxLink = -1;
static char g_NodeSearch[64] = {};
static bool g_ClosePrompt = false;
static bool g_FirstFrame = true;
static int g_EvalRev = -1;
static std::vector<int> g_FreedLinks, g_FreedNodes;

static const ImVec4 kLinkColor(0.45f, 0.85f, 0.55f, 1.f);
static const ImVec4 kTitleColor(0.55f, 0.90f, 0.60f, 1.f);
static const float kNodeW = 190.f;
static const float kSocket = 9.f;
static const float kSocketGap = 4.f;
static const float kWidgetColumn = 82.f;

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

static const char* TypeName(MatNodeType t)
{
    switch (t)
    {
    case MatNodeType::Texture: return "Texture";
    case MatNodeType::Color: return "Color";
    case MatNodeType::Float: return "Float";
    case MatNodeType::Math: return "Math";
    case MatNodeType::Output: return "Output";
    case MatNodeType::Split: return "Split";
    case MatNodeType::Combine: return "Combine";
    case MatNodeType::OneMinus: return "OneMinus";
    case MatNodeType::Clamp: return "Clamp";
    }
    return "Node";
}

static int InputCount(MatNodeType t)
{
    switch (t)
    {
    case MatNodeType::Math: return 2;
    case MatNodeType::Split:
    case MatNodeType::OneMinus:
    case MatNodeType::Clamp: return 1;
    case MatNodeType::Combine: return 3;
    case MatNodeType::Output: return 5;
    default: return 0;
    }
}

static int OutputCount(MatNodeType t)
{
    switch (t)
    {
    case MatNodeType::Split: return 3;
    case MatNodeType::Output: return 0;
    default: return 1;
    }
}

static const char* InputName(MatNodeType t, int i)
{
    static const char* math[] = { "A", "B" };
    static const char* split[] = { "RGB" };
    static const char* combine[] = { "R", "G", "B" };
    static const char* unary[] = { "X" };
    static const char* output[] = { "BaseColor", "Roughness", "Metalness", "Normal", "Emissive" };
    switch (t)
    {
    case MatNodeType::Math: return math[i];
    case MatNodeType::Split: return split[i];
    case MatNodeType::Combine: return combine[i];
    case MatNodeType::OneMinus:
    case MatNodeType::Clamp: return unary[i];
    case MatNodeType::Output: return output[i];
    default: return "";
    }
}

static const char* OutputName(MatNodeType t, int i)
{
    static const char* tex[] = { "RGBA" };
    static const char* color[] = { "RGB" };
    static const char* value[] = { "Value" };
    static const char* math[] = { "Out" };
    static const char* split[] = { "R", "G", "B" };
    static const char* oneMinus[] = { "1-X" };
    static const char* clamp[] = { "clamp" };
    switch (t)
    {
    case MatNodeType::Texture: return tex[i];
    case MatNodeType::Color: return color[i];
    case MatNodeType::Float: return value[i];
    case MatNodeType::Math: return math[i];
    case MatNodeType::Split: return split[i];
    case MatNodeType::Combine: return color[i];
    case MatNodeType::OneMinus: return oneMinus[i];
    case MatNodeType::Clamp: return clamp[i];
    default: return "";
    }
}

static ed::PinId MakePinId(int nodeId, int pin, bool output)
{
    return ed::PinId(uintptr_t(nodeId) * 256 + uintptr_t(pin) * 2 + (output ? 1 : 0));
}

static void DecodePin(ed::PinId id, int& nodeId, int& pin, bool& output)
{
    const uintptr_t v = id.Get();
    nodeId = int(v / 256);
    pin = int((v % 256) / 2);
    output = (v & 1) != 0;
}

static MatNode* FindNodeMut(int id)
{
    for (auto& n : g_Graph.nodes)
        if (n.id == id)
            return &n;
    return nullptr;
}

static bool WouldCycle(const MaterialGraph& g, int fromNode, int toNode, int ignoreToNode = -1, int ignoreToPin = -1)
{
    std::vector<int> stack = { fromNode };
    std::unordered_set<int> seen;
    while (!stack.empty())
    {
        const int cur = stack.back();
        stack.pop_back();
        if (cur == toNode)
            return true;
        if (!seen.insert(cur).second)
            continue;
        for (const auto& l : g.links)
            if (l.toNode == cur && !(l.toNode == ignoreToNode && l.toPin == ignoreToPin))
                stack.push_back(l.fromNode);
    }
    return false;
}

static bool RemoveNode(int id, bool notify)
{
    const size_t before = g_Graph.nodes.size();
    if (notify)
    {
        for (const auto& l : g_Graph.links)
            if (l.fromNode == id || l.toNode == id)
                g_FreedLinks.push_back(l.id);
        g_FreedNodes.push_back(id);
    }
    g_Graph.nodes.erase(std::remove_if(g_Graph.nodes.begin(), g_Graph.nodes.end(),
        [id](const MatNode& n) { return n.id == id; }), g_Graph.nodes.end());
    g_Graph.links.erase(std::remove_if(g_Graph.links.begin(), g_Graph.links.end(),
        [id](const MatLink& l) { return l.fromNode == id || l.toNode == id; }), g_Graph.links.end());
    g_KnownNodes.erase(id);
    return g_Graph.nodes.size() != before;
}

static void AddNode(MatNodeType t, const ImVec2& pos)
{
    MatNode n;
    n.id = g_Graph.nextId++;
    n.type = t;
    n.x = std::floor(pos.x);
    n.y = std::floor(pos.y);
    g_Graph.nodes.push_back(n);
    g_Revision++;
}

static void ValidateGraph()
{
    for (auto& n : g_Graph.nodes)
    {
        n.x = std::floor(n.x);
        n.y = std::floor(n.y);
    }
    std::unordered_set<int> nodeIds;
    g_Graph.nodes.erase(std::remove_if(g_Graph.nodes.begin(), g_Graph.nodes.end(),
        [&nodeIds](const MatNode& n) { return !nodeIds.insert(n.id).second; }), g_Graph.nodes.end());
    MaterialGraph kept;
    kept.nodes = g_Graph.nodes;
    for (const auto& l : g_Graph.links)
    {
        const MatNode* src = FindNode(g_Graph, l.fromNode);
        const MatNode* dst = FindNode(g_Graph, l.toNode);
        if (!src || !dst || l.fromPin < 0 || l.fromPin >= OutputCount(src->type) || l.toPin < 0 || l.toPin >= InputCount(dst->type))
            continue;
        bool occupied = false;
        for (const auto& k : kept.links)
            if (k.toNode == l.toNode && k.toPin == l.toPin)
                occupied = true;
        if (occupied || WouldCycle(kept, l.fromNode, l.toNode))
            continue;
        kept.links.push_back(l);
    }
    g_Graph.links = std::move(kept.links);
}

static void PushUndoSnapshot(const MaterialGraph& g)
{
    g_Undo.push_back(g);
    if (g_Undo.size() > 64)
        g_Undo.erase(g_Undo.begin());
    g_Redo.clear();
}

static bool ContainsInsensitive(const char* text, const char* needle)
{
    std::string a = text, b = needle;
    std::transform(a.begin(), a.end(), a.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    std::transform(b.begin(), b.end(), b.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    return a.find(b) != std::string::npos;
}

static bool PinLinked(const MatNode& n, int pin, bool output)
{
    for (const auto& l : g_Graph.links)
        if (output ? (l.fromNode == n.id && l.fromPin == pin) : (l.toNode == n.id && l.toPin == pin))
            return true;
    return false;
}

static void DrawSocket(const ImVec2& center, float radius, bool linked)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (linked)
    {
        dl->AddCircleFilled(center, radius, IM_COL32(60, 255, 120, 255), 16);
    }
    else
    {
        dl->AddCircleFilled(center, radius, IM_COL32(24, 26, 29, 255), 16);
        dl->AddCircle(center, radius, IM_COL32(60, 255, 120, 170), 16);
    }
}

static float TextCenterY()
{
    return std::floor((ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f) - 1.f;
}

static void DrawInputPin(const MatNode& n, int i)
{
    ed::BeginPin(MakePinId(n.id + 1, i, false), ed::PinKind::Input);
    ImGui::Dummy(ImVec2(kSocket, kSocket));
    const ImVec2 smin = ImGui::GetItemRectMin(), smax = ImGui::GetItemRectMax();
    ImGui::SameLine(0.f, kSocketGap);
    ImGui::TextUnformatted(InputName(n.type, i));
    const float cy = TextCenterY();
    DrawSocket(ImVec2((smin.x + smax.x) * 0.5f, cy), (smax.x - smin.x) * 0.42f, PinLinked(n, i, false));
    ed::PinPivotRect(ImVec2(smin.x, cy), ImVec2(smin.x, cy));
    ed::EndPin();
}

static void DrawOutputPin(const MatNode& n, int i)
{
    ed::BeginPin(MakePinId(n.id + 1, i, true), ed::PinKind::Output);
    ImGui::TextUnformatted(OutputName(n.type, i));
    const float cy = TextCenterY();
    ImGui::SameLine(0.f, kSocketGap);
    ImGui::Dummy(ImVec2(kSocket, kSocket));
    const ImVec2 smin = ImGui::GetItemRectMin(), smax = ImGui::GetItemRectMax();
    DrawSocket(ImVec2((smin.x + smax.x) * 0.5f, cy), (smax.x - smin.x) * 0.42f, PinLinked(n, i, true));
    ed::PinPivotRect(ImVec2(smax.x, cy), ImVec2(smax.x, cy));
    ed::EndPin();
}

static void DrawDefaultWidget(MatNode& n, int i)
{
    ImGui::SetNextItemWidth(kNodeW - kWidgetColumn);
    switch (i)
    {
    case 0:
    {
        float c[4] = { n.defBaseColor.x, n.defBaseColor.y, n.defBaseColor.z, n.defBaseColor.w };
        if (ImGui::ColorEdit4("##defbase", c, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoAlpha))
        {
            n.defBaseColor = dm::float4(c[0], c[1], c[2], c[3]);
            g_Revision++;
        }
        break;
    }
    case 1:
        if (ImGui::DragFloat("##defrough", &n.defRoughness, 0.01f, 0.f, 1.f, "%.2f"))
            g_Revision++;
        break;
    case 2:
        if (ImGui::DragFloat("##defmetal", &n.defMetalness, 0.01f, 0.f, 1.f, "%.2f"))
            g_Revision++;
        break;
    case 4:
    {
        float c[4] = { n.defEmissive.x, n.defEmissive.y, n.defEmissive.z, n.defEmissive.w };
        if (ImGui::ColorEdit4("##defemissive", c, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoAlpha))
        {
            n.defEmissive = dm::float4(c[0], c[1], c[2], c[3]);
            g_Revision++;
        }
        break;
    }
    default:
        break;
    }
}

static void DrawNodeContent(MatNode& n, const std::filesystem::path& rootDir)
{
    switch (n.type)
    {
    case MatNodeType::Texture:
    {
        char buf[512];
        snprintf(buf, sizeof(buf), "%s", n.texture.c_str());
        ImGui::SetNextItemWidth(kNodeW);
        if (ImGui::InputText("##tex", buf, sizeof(buf)))
        {
            n.texture = buf;
            g_Revision++;
        }
        if (!n.texture.empty())
        {
            const GLuint th = GetThumb((rootDir / n.texture).generic_string());
            if (th)
                ImGui::Image((ImTextureID)(intptr_t)th, ImVec2(64, 64));
        }
        break;
    }
    case MatNodeType::Color:
    {
        float c[4] = { n.color.x, n.color.y, n.color.z, n.color.w };
        ImGui::SetNextItemWidth(kNodeW);
        if (ImGui::ColorEdit4("##col", c, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoAlpha))
        {
            n.color = dm::float4(c[0], c[1], c[2], c[3]);
            g_Revision++;
        }
        break;
    }
    case MatNodeType::Float:
        ImGui::SetNextItemWidth(kNodeW);
        if (ImGui::DragFloat("##val", &n.value, 0.01f, 0.f, 1.f, "%.2f"))
            g_Revision++;
        break;
    case MatNodeType::Math:
    {
        const char* ops[] = { "Add", "Multiply", "Lerp", "Power" };
        ImGui::SetNextItemWidth(kNodeW);
        if (ImGui::Combo("##op", &n.op, ops, 4))
            g_Revision++;
        break;
    }
    default:
        break;
    }
}

static void DrawNode(MatNode& n, const std::filesystem::path& rootDir)
{
    const ed::NodeId nid(uintptr_t(n.id + 1));
    if (!g_KnownNodes.count(n.id))
    {
        ed::SetNodePosition(nid, ImVec2(n.x, n.y));
        g_KnownNodes.insert(n.id);
    }
    ed::BeginNode(nid);
    ImGui::PushID(n.id);

    const float padL = ed::GetStyle().NodePadding.x;
    const float padR = ed::GetStyle().NodePadding.z;
    const float rowH = ImGui::GetFrameHeight();

    ImGui::TextColored(kTitleColor, "%s", TypeName(n.type));
    ImGui::Dummy(ImVec2(kNodeW, 1.f));
    {
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const float y = (a.y + b.y) * 0.5f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), IM_COL32(60, 255, 120, 70));
    }
    DrawNodeContent(n, rootDir);

    const int ni = InputCount(n.type);
    const int no = OutputCount(n.type);
    const int rows = std::max(ni, no);
    for (int i = 0; i < rows; i++)
    {
        ImGui::Dummy(ImVec2(0.f, rowH));
        if (i < ni)
        {
            ImGui::SameLine(-padL, 0.f);
            DrawInputPin(n, i);
        }
        if (n.type == MatNodeType::Output && i < ni && i != 3 && !PinLinked(n, i, false))
        {
            ImGui::SameLine(kWidgetColumn, 0.f);
            DrawDefaultWidget(n, i);
        }
        if (i < no)
        {
            const float labelW = ImGui::CalcTextSize(OutputName(n.type, i)).x;
            ImGui::SameLine(kNodeW + padR - kSocket - kSocketGap - labelW, 0.f);
            DrawOutputPin(n, i);
        }
    }
    ImGui::PopID();
    ed::EndNode();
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

    if (!glfwInit())
        return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    GLFWwindow* window = glfwCreateWindow(1200, 750, ("Material Editor - " + path).c_str(), nullptr, nullptr);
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

    {
        std::ifstream in(path);
        if (in.good())
        {
            std::stringstream ss;
            ss << in.rdbuf();
            Json::Value root;
            Json::CharReaderBuilder builder;
            std::string errs;
            std::istringstream iss(ss.str());
            if (Json::parseFromStream(builder, iss, &root, &errs) && root.isObject())
                g_Graph = LoadGraph(root);
        }
    }
    if (g_Graph.nodes.empty())
    {
        MatNode n;
        n.id = g_Graph.nextId++;
        n.type = MatNodeType::Output;
        n.x = 400;
        n.y = 100;
        g_Graph.nodes.push_back(n);
    }
    ValidateGraph();
    g_Committed = g_Graph;
    g_CommittedRev = g_Revision;

    ed::Config config;
    config.SettingsFile = nullptr;
    config.EnableSmoothZoom = true;
    ed::EditorContext* ctx = ed::CreateEditor(&config);
    ed::SetCurrentEditor(ctx);
    ed::Style& es = ed::GetStyle();
    es.NodeRounding = 4.f;
    es.NodeBorderWidth = 1.5f;
    es.HoveredNodeBorderWidth = 2.5f;
    es.SelectedNodeBorderWidth = 2.5f;
    es.PinRadius = 4.f;
    es.Colors[ed::StyleColor_Bg] = ImColor(IM_COL32(22, 23, 25, 255));
    es.Colors[ed::StyleColor_Grid] = ImColor(IM_COL32(60, 255, 120, 22));
    es.Colors[ed::StyleColor_NodeBg] = ImColor(IM_COL32(33, 36, 40, 255));
    es.Colors[ed::StyleColor_NodeBorder] = ImColor(IM_COL32(60, 255, 120, 90));
    es.Colors[ed::StyleColor_HovNodeBorder] = ImColor(IM_COL32(60, 255, 120, 230));
    es.Colors[ed::StyleColor_SelNodeBorder] = ImColor(IM_COL32(60, 255, 120, 255));
    es.Colors[ed::StyleColor_NodeSelRect] = ImColor(IM_COL32(60, 255, 120, 40));
    es.Colors[ed::StyleColor_NodeSelRectBorder] = ImColor(IM_COL32(60, 255, 120, 120));
    es.Colors[ed::StyleColor_PinRect] = ImColor(IM_COL32(60, 255, 120, 25));
    es.Colors[ed::StyleColor_PinRectBorder] = ImColor(IM_COL32(60, 255, 120, 110));
    es.Colors[ed::StyleColor_HovLinkBorder] = ImColor(IM_COL32(60, 255, 120, 230));
    es.Colors[ed::StyleColor_SelLinkBorder] = ImColor(IM_COL32(255, 200, 80, 255));
    ed::SetCurrentEditor(nullptr);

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

        if (g_EvalRev != g_Revision)
        {
            g_PBR = EvaluatePBR(g_Graph);
            g_EvalRev = g_Revision;
        }

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Material Editor", nullptr,
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::TextDisabled("%s", path.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Save"))
        {
            SaveToFile(g_Graph, path);
            std::remove((path + ".live").c_str());
            g_LastLiveRev = g_Revision;
        }
        ImGui::SameLine();
        if (ImGui::Button("Add Node"))
            g_OpenAddMenu = true;
        ImGui::Separator();

        ImGui::BeginChild("PreviewPane", ImVec2(300, 0), true);
        ImGui::TextDisabled("Material preview");
        {
            GLuint th = 0;
            if (g_PBR.baseColor.tex && !g_PBR.baseColor.texture.empty())
                th = GetThumb((rootDir / g_PBR.baseColor.texture).generic_string());
            if (th)
                ImGui::Image((ImTextureID)(intptr_t)th, ImVec2(220, 220));
            else
                ImGui::ColorButton("##flat", ImVec4(g_PBR.baseColor.color.x, g_PBR.baseColor.color.y, g_PBR.baseColor.color.z, 1.f),
                    ImGuiColorEditFlags_NoTooltip, ImVec2(220, 220));
            ImGui::Text("rough %.2f  metal %.2f", g_PBR.roughness, g_PBR.metalness);
        }
        ImGui::EndChild();
        ImGui::SameLine();

        ed::SetCurrentEditor(ctx);
        ed::Begin("MaterialGraph", ImVec2(0, 0));
        const ImVec2 editorMin = ImGui::GetItemRectMin();
        const ImVec2 editorSize = ImGui::GetItemRectSize();

        for (auto& n : g_Graph.nodes)
            DrawNode(n, rootDir);
        for (const auto& l : g_Graph.links)
            ed::Link(ed::LinkId(uintptr_t(l.id + 1)), MakePinId(l.fromNode + 1, l.fromPin, true), MakePinId(l.toNode + 1, l.toPin, false), kLinkColor, 2.f);

        if (ed::BeginCreate())
        {
            ed::PinId startId, endId;
            if (ed::QueryNewLink(&startId, &endId))
            {
                if (startId && endId)
                {
                    int sn = 0, sp = 0, tn = 0, tp = 0;
                    bool so = false, to = false;
                    DecodePin(startId, sn, sp, so);
                    DecodePin(endId, tn, tp, to);
                    if (so == to || sn == tn)
                    {
                        ed::RejectNewItem(ImVec4(1.f, 0.3f, 0.3f, 1.f), 2.f);
                    }
                    else
                    {
                        if (!so)
                        {
                            std::swap(startId, endId);
                            std::swap(sn, tn);
                            std::swap(sp, tp);
                        }
                        const MatNode* src = FindNode(g_Graph, sn - 1);
                        const MatNode* dst = FindNode(g_Graph, tn - 1);
                        if (!src || !dst || sp >= OutputCount(src->type) || tp >= InputCount(dst->type) || WouldCycle(g_Graph, sn - 1, tn - 1, tn - 1, tp))
                        {
                            ed::RejectNewItem(ImVec4(1.f, 0.3f, 0.3f, 1.f), 2.f);
                        }
                        else if (ed::AcceptNewItem())
                        {
                            for (const auto& old : g_Graph.links)
                                if (old.toNode == tn - 1 && old.toPin == tp)
                                    g_FreedLinks.push_back(old.id);
                            g_Graph.links.erase(std::remove_if(g_Graph.links.begin(), g_Graph.links.end(),
                                [&](const MatLink& l) { return l.toNode == tn - 1 && l.toPin == tp; }), g_Graph.links.end());
                            MatLink l;
                            l.id = g_Graph.nextId++;
                            l.fromNode = sn - 1;
                            l.fromPin = sp;
                            l.toNode = tn - 1;
                            l.toPin = tp;
                            g_Graph.links.push_back(l);
                            ed::Link(ed::LinkId(uintptr_t(l.id + 1)), startId, endId, kLinkColor, 2.f);
                            g_Revision++;
                        }
                    }
                }
            }
        }
        ed::EndCreate();

        std::vector<int> delLinks, delNodes;
        if (ed::BeginDelete())
        {
            ed::LinkId lid;
            while (ed::QueryDeletedLink(&lid))
                if (ed::AcceptDeletedItem())
                    delLinks.push_back(int(lid.Get()) - 1);
            ed::NodeId nid;
            while (ed::QueryDeletedNode(&nid))
                if (ed::AcceptDeletedItem())
                    delNodes.push_back(int(nid.Get()) - 1);
        }
        ed::EndDelete();
        if (!delLinks.empty() || !delNodes.empty())
        {
            bool changed = false;
            for (int id : delNodes)
                changed |= RemoveNode(id, false);
            const size_t linksBefore = g_Graph.links.size();
            for (int id : delLinks)
                g_Graph.links.erase(std::remove_if(g_Graph.links.begin(), g_Graph.links.end(),
                    [id](const MatLink& l) { return l.id == id; }), g_Graph.links.end());
            changed |= g_Graph.links.size() != linksBefore;
            if (changed)
                g_Revision++;
        }

        if (ed::BeginShortcut())
        {
            if (ed::AcceptDuplicate())
            {
                ed::NodeId sel[64];
                const int count = ed::GetSelectedNodes(sel, 64);
                for (int i = 0; i < count; i++)
                {
                    const MatNode* src = FindNode(g_Graph, int(sel[i].Get()) - 1);
                    if (!src)
                        continue;
                    MatNode copy = *src;
                    copy.id = g_Graph.nextId++;
                    copy.x += 40;
                    copy.y += 40;
                    g_Graph.nodes.push_back(copy);
                    g_Revision++;
                }
            }
        }
        ed::EndShortcut();

        if (ed::ShowBackgroundContextMenu())
        {
            g_MenuPos = ed::ScreenToCanvas(ImGui::GetMousePos());
            ImGui::OpenPopup("AddNodeMenu");
        }
        ed::NodeId ctxNodeId;
        if (ed::ShowNodeContextMenu(&ctxNodeId))
        {
            g_CtxNode = int(ctxNodeId.Get()) - 1;
            ImGui::OpenPopup("NodeCtxMenu");
        }
        ed::LinkId ctxLinkId;
        if (ed::ShowLinkContextMenu(&ctxLinkId))
        {
            g_CtxLink = int(ctxLinkId.Get()) - 1;
            ImGui::OpenPopup("LinkCtxMenu");
        }
        if (g_OpenAddMenu)
        {
            g_MenuPos = ed::ScreenToCanvas(editorMin + editorSize * 0.5f);
            ImGui::OpenPopup("AddNodeMenu");
            g_OpenAddMenu = false;
        }

        if (ImGui::BeginPopup("AddNodeMenu"))
        {
            ImGui::PushItemWidth(160);
            ImGui::InputTextWithHint("##search", "Search nodes...", g_NodeSearch, sizeof(g_NodeSearch));
            ImGui::PopItemWidth();
            ImGui::Separator();
            static const struct { const char* name; MatNodeType type; } kItems[] = {
                { "Texture", MatNodeType::Texture },
                { "Color", MatNodeType::Color },
                { "Float", MatNodeType::Float },
                { "Math", MatNodeType::Math },
                { "Output", MatNodeType::Output },
                { "Split", MatNodeType::Split },
                { "Combine", MatNodeType::Combine },
                { "OneMinus", MatNodeType::OneMinus },
                { "Clamp", MatNodeType::Clamp },
            };
            for (const auto& it : kItems)
            {
                if (g_NodeSearch[0] && !ContainsInsensitive(it.name, g_NodeSearch))
                    continue;
                if (ImGui::MenuItem(it.name))
                {
                    AddNode(it.type, g_MenuPos);
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("NodeCtxMenu"))
        {
            MatNode* n = FindNodeMut(g_CtxNode);
            if (n)
            {
                if (ImGui::MenuItem("Duplicate"))
                {
                    MatNode copy = *n;
                    copy.id = g_Graph.nextId++;
                    copy.x += 40;
                    copy.y += 40;
                    g_Graph.nodes.push_back(copy);
                    g_Revision++;
                }
                if (ImGui::MenuItem("Disconnect All"))
                {
                    const int id = n->id;
                    for (const auto& l : g_Graph.links)
                        if (l.fromNode == id || l.toNode == id)
                            g_FreedLinks.push_back(l.id);
                    const size_t before = g_Graph.links.size();
                    g_Graph.links.erase(std::remove_if(g_Graph.links.begin(), g_Graph.links.end(),
                        [id](const MatLink& l) { return l.fromNode == id || l.toNode == id; }), g_Graph.links.end());
                    if (g_Graph.links.size() != before)
                        g_Revision++;
                }
                if (ImGui::MenuItem("Delete"))
                {
                    if (RemoveNode(g_CtxNode, true))
                        g_Revision++;
                }
            }
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("LinkCtxMenu"))
        {
            if (ImGui::MenuItem("Delete"))
            {
                const int id = g_CtxLink;
                const size_t before = g_Graph.links.size();
                g_Graph.links.erase(std::remove_if(g_Graph.links.begin(), g_Graph.links.end(),
                    [id](const MatLink& l) { return l.id == id; }), g_Graph.links.end());
                if (g_Graph.links.size() != before)
                {
                    g_FreedLinks.push_back(id);
                    g_Revision++;
                }
            }
            ImGui::EndPopup();
        }

        bool moved = false;
        for (auto& n : g_Graph.nodes)
        {
            const ImVec2 p = ed::GetNodePosition(ed::NodeId(uintptr_t(n.id + 1)));
            if (std::abs(p.x - n.x) > 0.01f || std::abs(p.y - n.y) > 0.01f)
            {
                n.x = p.x;
                n.y = p.y;
                moved = true;
            }
        }
        g_MoveActive = moved;
        if (moved)
            g_Revision++;

        ed::End();
        for (int id : g_FreedLinks)
        {
            const ed::LinkId lid(uintptr_t(id + 1));
            ed::DeselectLink(lid);
            ed::DeleteLink(lid);
        }
        for (int id : g_FreedNodes)
        {
            const ed::NodeId nid(uintptr_t(id + 1));
            ed::DeselectNode(nid);
            ed::DeleteNode(nid);
        }
        g_FreedLinks.clear();
        g_FreedNodes.clear();
        if (g_FirstFrame)
        {
            ed::NavigateToContent(0.f);
            g_FirstFrame = false;
        }
        ed::SetCurrentEditor(nullptr);

        ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl && !ImGui::IsAnyItemActive() && !g_MoveActive)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Z) && !g_Undo.empty())
            {
                if (g_Revision != g_CommittedRev)
                {
                    PushUndoSnapshot(g_Committed);
                    g_Committed = g_Graph;
                    g_CommittedRev = g_Revision;
                }
                g_Redo.push_back(g_Graph);
                g_Graph = g_Undo.back();
                g_Undo.pop_back();
                g_KnownNodes.clear();
                g_Revision++;
                g_Committed = g_Graph;
                g_CommittedRev = g_Revision;
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_Y) && !g_Redo.empty())
            {
                g_Undo.push_back(g_Graph);
                g_Graph = g_Redo.back();
                g_Redo.pop_back();
                g_KnownNodes.clear();
                g_Revision++;
                g_Committed = g_Graph;
                g_CommittedRev = g_Revision;
            }
        }

        if (g_Revision != g_CommittedRev && !ImGui::IsAnyItemActive() && !g_MoveActive)
        {
            PushUndoSnapshot(g_Committed);
            g_Committed = g_Graph;
            g_CommittedRev = g_Revision;
        }

        if (g_ClosePrompt)
            ImGui::OpenPopup("Unsaved changes");
        if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text("Keep changes to this material?");
            if (ImGui::Button("Keep", ImVec2(120, 0)))
            {
                SaveToFile(g_Graph, path);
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
        if (g_Revision != g_LastLiveRev && !ImGui::IsAnyItemActive() && !g_MoveActive)
        {
            SaveToFile(g_Graph, path + ".live");
            g_LastLiveRev = g_Revision;
        }
        ImGui::End();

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
