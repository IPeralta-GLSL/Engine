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

static ImVec2 g_PreviewMin(0, 0), g_PreviewMax(0, 0);
static std::unordered_map<int, std::pair<ImVec2, int>> g_Pins;
static int g_DragFromPin = -1;

struct SpherePreview
{
    GLuint prog = 0, vao = 0, vbo = 0, ibo = 0;
    int indexCount = 0;
    GLint uMVP = -1, uModel = -1, uParams = -1, uTex = -1;
    bool ok = false;

    void Init()
    {
        const char* vs =
            "#version 150\n"
            "in vec3 aPos; in vec3 aNormal; in vec2 aUV;\n"
            "uniform mat4 uMVP; uniform mat4 uModel;\n"
            "out vec3 vN; out vec2 vUV; out vec3 vP;\n"
            "void main(){ gl_Position=uMVP*vec4(aPos,1.0); vN=mat3(uModel)*aNormal; vUV=aUV; vP=(uModel*vec4(aPos,1.0)).xyz; }\n";
        const char* fs =
            "#version 150\n"
            "in vec3 vN; in vec2 vUV; in vec3 vP;\n"
            "uniform mat4 uParams; uniform sampler2D uTex;\n"
            "out vec4 frag;\n"
            "void main(){\n"
            "  vec3 base=uParams[0].rgb; float rough=uParams[0].a;\n"
            "  vec3 L=normalize(uParams[1].rgb); float useTex=uParams[1].a;\n"
            "  if(useTex>0.5) base*=texture(uTex,vUV).rgb;\n"
            "  vec3 N=normalize(vN); vec3 V=normalize(-vP);\n"
            "  float diff=max(dot(N,L),0.0);\n"
            "  vec3 H=normalize(L+V);\n"
            "  float shin=mix(128.0,4.0,rough);\n"
            "  float spec=pow(max(dot(N,H),0.0),shin)*(1.0-rough);\n"
            "  frag=vec4(base*(0.15+diff*0.9)+vec3(spec),1.0);\n"
            "}\n";
        GLuint v = glCreateShader(GL_VERTEX_SHADER);
        glShaderSource(v, 1, &vs, nullptr);
        glCompileShader(v);
        GLuint f = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(f, 1, &fs, nullptr);
        glCompileShader(f);
        prog = glCreateProgram();
        glAttachShader(prog, v);
        glAttachShader(prog, f);
        glLinkProgram(prog);
        glDeleteShader(v);
        glDeleteShader(f);
        GLint linked = 0;
        glGetProgramiv(prog, GL_LINK_STATUS, &linked);
        if (!linked)
            return;
        uMVP = glGetUniformLocation(prog, "uMVP");
        uModel = glGetUniformLocation(prog, "uModel");
        uParams = glGetUniformLocation(prog, "uParams");
        uTex = glGetUniformLocation(prog, "uTex");

        std::vector<float> verts;
        std::vector<unsigned int> idx;
        const int seg = 48, rings = 24;
        for (int r = 0; r <= rings; r++)
        {
            const float phi = 3.14159265f * r / rings;
            for (int s = 0; s <= seg; s++)
            {
                const float theta = 2.f * 3.14159265f * s / seg;
                const float x = sinf(phi) * cosf(theta), y = cosf(phi), z = sinf(phi) * sinf(theta);
                verts.push_back(x); verts.push_back(y); verts.push_back(z);
                verts.push_back(x); verts.push_back(y); verts.push_back(z);
                verts.push_back(float(s) / seg); verts.push_back(float(r) / rings);
            }
        }
        for (int r = 0; r < rings; r++)
            for (int s = 0; s < seg; s++)
            {
                const unsigned int a = r * (seg + 1) + s, b = a + seg + 1;
                idx.push_back(a); idx.push_back(b); idx.push_back(a + 1);
                idx.push_back(a + 1); idx.push_back(b); idx.push_back(b + 1);
            }
        indexCount = int(idx.size());
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &ibo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
        glBindVertexArray(0);
        ok = true;
    }

    void Render(const ImVec2& mn, const ImVec2& mx, const dm::float3& base, float rough, GLuint tex, bool useTex, float time)
    {
        if (!ok || mx.x <= mn.x || mx.y <= mn.y)
            return;
        const int x = int(mn.x), y = int(mn.y), w = int(mx.x - mn.x), h = int(mx.y - mn.y);
        glViewport(x, y, w, h);
        glScissor(x, y, w, h);
        glEnable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glClearColor(0.086f, 0.090f, 0.098f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        const float c = cosf(time * 0.5f), s = sinf(time * 0.5f);
        dm::float4x4 model = dm::float4x4(
            dm::float4(c, 0, -s, 0),
            dm::float4(0, 1, 0, 0),
            dm::float4(s, 0, c, 0),
            dm::float4(0, 0, 0, 1));
        dm::float4x4 view = dm::float4x4(
            dm::float4(1, 0, 0, 0),
            dm::float4(0, 1, 0, 0),
            dm::float4(0, 0, 1, 0),
            dm::float4(0, 0, -3.2f, 1));
        const float fov = 45.f * 3.14159265f / 180.f;
        const float ff = 1.f / tanf(fov * 0.5f);
        const float near = 0.1f, far = 100.f;
        dm::float4x4 proj = dm::float4x4(
            dm::float4(ff, 0, 0, 0),
            dm::float4(0, ff, 0, 0),
            dm::float4(0, 0, (far + near) / (near - far), -1),
            dm::float4(0, 0, 2 * far * near / (near - far), 0));
        const dm::float4x4 mvp = model * view * proj;

        glUseProgram(prog);
        glUniformMatrix4fv(uMVP, 1, GL_TRUE, &mvp[0][0]);
        glUniformMatrix4fv(uModel, 1, GL_TRUE, &model[0][0]);
        dm::float4x4 params = dm::float4x4(
            dm::float4(base.x, base.y, base.z, rough),
            dm::float4(0.5f, 0.8f, 0.6f, useTex ? 1.f : 0.f),
            dm::float4(0, 0, 0, 0),
            dm::float4(0, 0, 0, 1));
        glUniformMatrix4fv(uParams, 1, GL_TRUE, &params[0][0]);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
        glUniform1i(uTex, 0);
        glBindVertexArray(vao);
        glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, nullptr);
        glBindVertexArray(0);
        glUseProgram(0);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_SCISSOR_TEST);
    }
};

static SpherePreview g_Sphere;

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
    auto recordPin = [&](ed::PinId id, int kind)
    {
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        g_Pins[int(id.Get())] = { ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f), kind };
    };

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
    g_Sphere.Init();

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
            SaveToFile(graph, path);
        ImGui::SameLine();
        if (ImGui::Button("Add Node"))
            ImGui::OpenPopup("AddNodeMenu");
        if (ImGui::BeginPopup("AddNodeMenu"))
        {
            if (ImGui::MenuItem("Texture")) { pushUndo(); AddNode(graph, MatNodeType::Texture, 100, 100); }
            if (ImGui::MenuItem("Color")) { pushUndo(); AddNode(graph, MatNodeType::Color, 100, 200); }
            if (ImGui::MenuItem("Float")) { pushUndo(); AddNode(graph, MatNodeType::Float, 100, 300); }
            if (ImGui::MenuItem("Math")) { pushUndo(); AddNode(graph, MatNodeType::Math, 100, 400); }
            if (ImGui::MenuItem("Output")) { pushUndo(); AddNode(graph, MatNodeType::Output, 400, 100); }
            ImGui::EndPopup();
        }
        ImGui::Separator();

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("PreviewPane", ImVec2(280, 0), false);
        ImGui::Dummy(ImVec2(256, 256));
        g_PreviewMin = ImGui::GetItemRectMin();
        g_PreviewMax = ImGui::GetItemRectMax();
        ImGui::TextDisabled("Material preview");
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::SameLine();

        ed::Begin("NodeCanvas");
        g_Pins.clear();
        for (auto& n : graph.nodes)
        {
            ed::BeginNode(ed::NodeId(n.id));
            const char* typeName[] = { "Texture", "Color", "Float", "Math", "Output" };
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
                recordPin(OutPin(n.id, 0), 1);
                char buf[512];
                snprintf(buf, sizeof(buf), "%s", n.texture.c_str());
                ImGui::PushItemWidth(160);
                if (ImGui::InputText("##tex", buf, sizeof(buf)))
                    n.texture = buf;
                trackEdit();
                ImGui::PopItemWidth();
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
                recordPin(OutPin(n.id, 0), 1);
                ImGui::ColorEdit4("##col", &n.color.x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
                trackEdit();
            }
            else if (n.type == MatNodeType::Float)
            {
                ImGui::Text("Value");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                recordPin(OutPin(n.id, 0), 1);
                ImGui::PushItemWidth(120);
                ImGui::DragFloat("##val", &n.value, 0.01f, 0.f, 1.f);
                trackEdit();
                ImGui::PopItemWidth();
            }
            else if (n.type == MatNodeType::Math)
            {
                ed::BeginPin(InPin(n.id, 0), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                recordPin(InPin(n.id, 0), 0);
                ImGui::SameLine();
                ImGui::Text("A");
                ed::BeginPin(InPin(n.id, 1), ed::PinKind::Input);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                recordPin(InPin(n.id, 1), 0);
                ImGui::SameLine();
                ImGui::Text("B");
                ImGui::Text("Out");
                ImGui::SameLine();
                ed::BeginPin(OutPin(n.id, 0), ed::PinKind::Output);
                ImGui::Dummy(ImVec2(12, 12));
                ed::EndPin();
                recordPin(OutPin(n.id, 0), 1);
                const char* ops[] = { "Add", "Multiply", "Lerp", "Power" };
                ImGui::PushItemWidth(110);
                ImGui::Combo("##op", &n.op, ops, 4);
                trackEdit();
                ImGui::PopItemWidth();
            }
            else if (n.type == MatNodeType::Output)
            {
                const char* ins[] = { "BaseColor", "Roughness", "Metalness", "Normal", "Emissive" };
                for (int i = 0; i < 5; i++)
                {
                    ed::BeginPin(InPin(n.id, i), ed::PinKind::Input);
                    ImGui::Dummy(ImVec2(12, 12));
                    ed::EndPin();
                    recordPin(InPin(n.id, i), 0);
                    ImGui::SameLine();
                    ImGui::Text("%s", ins[i]);
                    bool connected = false;
                    for (const auto& l : graph.links)
                        if (l.toNode == n.id && l.toPin == i)
                            connected = true;
                    if (!connected)
                    {
                        ImGui::SameLine();
                        ImGui::PushItemWidth(90);
                        if (i == 0)
                            ImGui::ColorEdit3("##db", &n.defBaseColor.x, ImGuiColorEditFlags_NoInputs);
                        else if (i == 1)
                            ImGui::DragFloat("##dr", &n.defRoughness, 0.01f, 0.f, 1.f, "%.2f");
                        else if (i == 2)
                            ImGui::DragFloat("##dm", &n.defMetalness, 0.01f, 0.f, 1.f, "%.2f");
                        else if (i == 4)
                            ImGui::ColorEdit3("##de", &n.defEmissive.x, ImGuiColorEditFlags_NoInputs);
                        else
                            ImGui::TextDisabled("(texture)");
                        trackEdit();
                        ImGui::PopItemWidth();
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
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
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

        {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            auto pinAt = [&](const ImVec2& p) -> int
            {
                for (const auto& kv : g_Pins)
                    if (std::abs(p.x - kv.second.first.x) < 10.f && std::abs(p.y - kv.second.first.y) < 10.f)
                        return kv.first;
                return -1;
            };
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                const int p = pinAt(mouse);
                if (p >= 0 && g_Pins[p].second == 0)
                    g_DragFromPin = p;
            }
            if (g_DragFromPin >= 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                const auto it = g_Pins.find(g_DragFromPin);
                if (it != g_Pins.end())
                    ImGui::GetForegroundDrawList()->AddLine(it->second.first, mouse, IM_COL32(60, 255, 120, 255), 2.f);
            }
            if (g_DragFromPin >= 0 && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
            {
                const int a = g_DragFromPin;
                g_DragFromPin = -1;
                const int target = pinAt(mouse);
                if (target >= 0 && g_Pins[target].second == 1)
                {
                    const int fn = target / 100, fp = target % 100;
                    const int tn = a / 100, tp = (a % 100) - 50;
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
                }
            }
        }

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

        ImGui::Render();
        int w, h;
        glfwGetFramebufferSize(window, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.086f, 0.090f, 0.098f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        {
            GLuint tex = 0;
            bool useTex = false;
            if (p.baseColor.tex && !p.baseColor.texture.empty())
            {
                tex = GetThumb((rootDir / p.baseColor.texture).generic_string());
                useTex = tex != 0;
            }
            g_Sphere.Render(g_PreviewMin, g_PreviewMax, p.baseColor.color, p.roughness, tex, useTex, (float)glfwGetTime());
            glViewport(0, 0, w, h);
        }
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    SaveToFile(graph, path);
    ed::DestroyEditor(ctx);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
