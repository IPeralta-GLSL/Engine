#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_opengl3.h>
#include <backends/imgui_impl_opengl3_loader.h>
#include <GLFW/glfw3.h>
#include <ImNodeFlow.h>

#include <donut/engine/MaterialGraph.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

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

using namespace donut;
using namespace donut::engine;

static MatPBR g_PBR;
static int g_Revision = 0;
static int g_LastLiveRev = -1;
static char g_NodeSearch[64] = {};
static bool g_ClosePrompt = false;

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

struct FlowVal
{
    bool tex = false;
    std::string path;
    float r = 1, g = 1, b = 1, a = 1;
    float s = 0.5f;
};

static bool anyFilter(ImFlow::Pin*, ImFlow::Pin*) { return true; }

static FlowVal ValColor(float r, float g, float b) { FlowVal v; v.r = r; v.g = g; v.b = b; return v; }
static FlowVal ValScalar(float s) { FlowVal v; v.s = s; v.r = v.g = v.b = s; return v; }

struct MatFlowNode : ImFlow::BaseNode
{
    MatNodeType type;
    std::string texture;
    float color[4] = { 1, 1, 1, 1 };
    float value = 0.5f;
    int op = 0;
    float defBase[4] = { 1, 1, 1, 1 };
    float defRough = 0.5f, defMetal = 0.f, defEmissive[4] = { 0, 0, 0, 1 };
    std::vector<ImFlow::Pin*> ins, outs;
};

struct TextureNode : MatFlowNode
{
    std::shared_ptr<ImFlow::OutPin<FlowVal>> out;
    TextureNode()
    {
        type = MatNodeType::Texture;
        out = addOUT<FlowVal>("RGBA");
        outs.push_back(out.get());
        out->behaviour([this]() { FlowVal v; v.tex = true; v.path = texture; return v; });
    }
    void draw() override
    {
        char buf[512];
        snprintf(buf, sizeof(buf), "%s", texture.c_str());
        ImGui::PushItemWidth(150);
        if (ImGui::InputText("##tex", buf, sizeof(buf))) { texture = buf; g_Revision++; }
        ImGui::PopItemWidth();
        if (!texture.empty())
        {
            const GLuint th = GetThumb((ExeDir().parent_path() / texture).generic_string());
            if (th) ImGui::Image((ImTextureID)(intptr_t)th, ImVec2(64, 64));
        }
    }
};

struct ColorNode : MatFlowNode
{
    std::shared_ptr<ImFlow::OutPin<FlowVal>> out;
    ColorNode()
    {
        type = MatNodeType::Color;
        out = addOUT<FlowVal>("RGB");
        outs.push_back(out.get());
        out->behaviour([this]() { return ValColor(color[0], color[1], color[2]); });
    }
    void draw() override
    {
        if (ImGui::ColorEdit4("##col", color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar)) g_Revision++;
    }
};

struct FloatNode : MatFlowNode
{
    std::shared_ptr<ImFlow::OutPin<FlowVal>> out;
    FloatNode()
    {
        type = MatNodeType::Float;
        out = addOUT<FlowVal>("Value");
        outs.push_back(out.get());
        out->behaviour([this]() { return ValScalar(value); });
    }
    void draw() override
    {
        ImGui::PushItemWidth(110);
        if (ImGui::DragFloat("##val", &value, 0.01f, 0.f, 1.f)) g_Revision++;
        ImGui::PopItemWidth();
    }
};

struct MathNode : MatFlowNode
{
    std::shared_ptr<ImFlow::InPin<FlowVal>> a, b;
    std::shared_ptr<ImFlow::OutPin<FlowVal>> out;
    MathNode()
    {
        type = MatNodeType::Math;
        a = addIN<FlowVal>("A", ValScalar(0), anyFilter);
        b = addIN<FlowVal>("B", ValScalar(0), anyFilter);
        out = addOUT<FlowVal>("Out");
        ins.push_back(a.get()); ins.push_back(b.get()); outs.push_back(out.get());
        out->behaviour([this]()
        {
            const FlowVal x = a->val(), y = b->val();
            if (op == 0) { FlowVal v; v.r = x.r + y.r; v.g = x.g + y.g; v.b = x.b + y.b; v.s = x.s + y.s; return v; }
            if (op == 1) { FlowVal v; v.r = x.r * y.r; v.g = x.g * y.g; v.b = x.b * y.b; v.s = x.s * y.s; return v; }
            if (op == 2) { const float t = y.s; FlowVal v; v.r = x.r * (1 - t) + y.r * t; v.g = x.g * (1 - t) + y.g * t; v.b = x.b * (1 - t) + y.b * t; v.s = x.s * (1 - t) + y.s * t; return v; }
            return ValScalar(std::pow(std::max(0.f, x.s), y.s));
        });
    }
    void draw() override
    {
        const char* ops[] = { "Add", "Multiply", "Lerp", "Power" };
        ImGui::PushItemWidth(100);
        if (ImGui::Combo("##op", &op, ops, 4)) g_Revision++;
        ImGui::PopItemWidth();
    }
};

struct SplitNode : MatFlowNode
{
    std::shared_ptr<ImFlow::InPin<FlowVal>> in;
    std::shared_ptr<ImFlow::OutPin<FlowVal>> r, g, b;
    SplitNode()
    {
        type = MatNodeType::Split;
        in = addIN<FlowVal>("RGB", ValColor(1, 1, 1), anyFilter);
        r = addOUT<FlowVal>("R"); g = addOUT<FlowVal>("G"); b = addOUT<FlowVal>("B");
        ins.push_back(in.get()); outs.push_back(r.get()); outs.push_back(g.get()); outs.push_back(b.get());
        r->behaviour([this]() { return ValScalar(in->val().r); });
        g->behaviour([this]() { return ValScalar(in->val().g); });
        b->behaviour([this]() { return ValScalar(in->val().b); });
    }
    void draw() override {}
};

struct CombineNode : MatFlowNode
{
    std::shared_ptr<ImFlow::InPin<FlowVal>> r, g, b;
    std::shared_ptr<ImFlow::OutPin<FlowVal>> out;
    CombineNode()
    {
        type = MatNodeType::Combine;
        r = addIN<FlowVal>("R", ValScalar(0), anyFilter);
        g = addIN<FlowVal>("G", ValScalar(0), anyFilter);
        b = addIN<FlowVal>("B", ValScalar(0), anyFilter);
        out = addOUT<FlowVal>("RGB");
        ins.push_back(r.get()); ins.push_back(g.get()); ins.push_back(b.get()); outs.push_back(out.get());
        out->behaviour([this]() { return ValColor(r->val().s, g->val().s, b->val().s); });
    }
    void draw() override {}
};

struct UnaryNode : MatFlowNode
{
    std::shared_ptr<ImFlow::InPin<FlowVal>> in;
    std::shared_ptr<ImFlow::OutPin<FlowVal>> out;
    explicit UnaryNode(MatNodeType t)
    {
        type = t;
        in = addIN<FlowVal>("X", ValScalar(0), anyFilter);
        out = addOUT<FlowVal>(t == MatNodeType::OneMinus ? "1-X" : "clamp");
        ins.push_back(in.get()); outs.push_back(out.get());
        out->behaviour([this]()
        {
            const FlowVal x = in->val();
            if (type == MatNodeType::OneMinus) { FlowVal v; v.s = 1 - x.s; v.r = 1 - x.r; v.g = 1 - x.g; v.b = 1 - x.b; return v; }
            FlowVal v; v.s = std::min(1.f, std::max(0.f, x.s));
            v.r = std::min(1.f, std::max(0.f, x.r)); v.g = std::min(1.f, std::max(0.f, x.g)); v.b = std::min(1.f, std::max(0.f, x.b));
            return v;
        });
    }
    void draw() override {}
};

struct OutputNode : MatFlowNode
{
    std::shared_ptr<ImFlow::InPin<FlowVal>> base, rough, metal, normal, emissive;
    OutputNode()
    {
        type = MatNodeType::Output;
        base = addIN<FlowVal>("BaseColor", ValColor(1, 1, 1), anyFilter);
        rough = addIN<FlowVal>("Roughness", ValScalar(0.5f), anyFilter);
        metal = addIN<FlowVal>("Metalness", ValScalar(0.f), anyFilter);
        normal = addIN<FlowVal>("Normal", FlowVal{}, anyFilter);
        emissive = addIN<FlowVal>("Emissive", ValColor(0, 0, 0), anyFilter);
        ins.push_back(base.get()); ins.push_back(rough.get()); ins.push_back(metal.get()); ins.push_back(normal.get()); ins.push_back(emissive.get());
    }
    void draw() override
    {
        const FlowVal bc = base->val(), rg = rough->val(), mt = metal->val(), nm = normal->val(), em = emissive->val();
        g_PBR.baseColor.tex = bc.tex;
        g_PBR.baseColor.texture = bc.path;
        g_PBR.baseColor.color = dm::float4(bc.r, bc.g, bc.b, 1.f);
        g_PBR.roughness = rg.s;
        g_PBR.metalness = mt.s;
        g_PBR.normal.tex = nm.tex;
        g_PBR.normal.texture = nm.path;
        g_PBR.emissive.tex = em.tex;
        g_PBR.emissive.texture = em.path;
        g_PBR.emissive.color = dm::float4(em.r, em.g, em.b, 1.f);
    }
};

static MaterialGraph GraphFromFlow(ImFlow::ImNodeFlow& flow)
{
    MaterialGraph g;
    std::unordered_map<ImFlow::Pin*, std::pair<int, int>> pinMap;
    for (auto& [uid, node] : flow.getNodes())
    {
        auto* mn = dynamic_cast<MatFlowNode*>(node.get());
        if (!mn) continue;
        MatNode n;
        n.id = int(uid);
        n.type = mn->type;
        n.texture = mn->texture;
        n.color = dm::float4(mn->color[0], mn->color[1], mn->color[2], mn->color[3]);
        n.value = mn->value;
        n.op = mn->op;
        n.defBaseColor = dm::float4(mn->defBase[0], mn->defBase[1], mn->defBase[2], mn->defBase[3]);
        n.defRoughness = mn->defRough;
        n.defMetalness = mn->defMetal;
        n.defEmissive = dm::float4(mn->defEmissive[0], mn->defEmissive[1], mn->defEmissive[2], mn->defEmissive[3]);
        const ImVec2 p = mn->getPos();
        n.x = p.x; n.y = p.y;
        g.nodes.push_back(n);
        g.nextId = std::max(g.nextId, n.id + 1);
        for (size_t i = 0; i < mn->outs.size(); i++) pinMap[mn->outs[i]] = { n.id, int(i) };
        for (size_t i = 0; i < mn->ins.size(); i++) pinMap[mn->ins[i]] = { n.id, int(i) + 50 };
    }
    for (auto& wl : flow.getLinks())
    {
        auto l = wl.lock();
        if (!l) continue;
        auto fo = pinMap.find(l->left());
        auto fi = pinMap.find(l->right());
        if (fo == pinMap.end() || fi == pinMap.end()) continue;
        MatLink ml;
        ml.id = g.nextId++;
        ml.fromNode = fo->second.first;
        ml.fromPin = fo->second.second;
        ml.toNode = fi->second.first;
        ml.toPin = fi->second.second - 50;
        g.links.push_back(ml);
    }
    return g;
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

    ImFlow::ImNodeFlow flow("MaterialGraph");
    flow.getStyle().colors.background = IM_COL32(22, 23, 25, 255);
    flow.getStyle().colors.grid = IM_COL32(60, 255, 120, 22);
    flow.getStyle().colors.subGrid = IM_COL32(60, 255, 120, 8);
    auto nodeStyle = std::make_shared<ImFlow::NodeStyle>(IM_COL32(41, 82, 48, 255), ImColor(233, 241, 244, 255), 4.f);
    nodeStyle->bg = IM_COL32(33, 36, 40, 255);
    nodeStyle->border_color = IM_COL32(60, 255, 120, 90);
    nodeStyle->border_selected_color = IM_COL32(60, 255, 120, 230);

    MaterialGraph initial;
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
                initial = LoadGraph(root);
        }
    }

    auto addNodeByType = [&](MatNodeType t, const ImVec2& pos, const MatNode* src) -> MatFlowNode*
    {
        MatFlowNode* mn = nullptr;
        if (t == MatNodeType::Texture) mn = flow.addNode<TextureNode>(pos).get();
        else if (t == MatNodeType::Color) mn = flow.addNode<ColorNode>(pos).get();
        else if (t == MatNodeType::Float) mn = flow.addNode<FloatNode>(pos).get();
        else if (t == MatNodeType::Math) mn = flow.addNode<MathNode>(pos).get();
        else if (t == MatNodeType::Split) mn = flow.addNode<SplitNode>(pos).get();
        else if (t == MatNodeType::Combine) mn = flow.addNode<CombineNode>(pos).get();
        else if (t == MatNodeType::OneMinus) mn = flow.addNode<UnaryNode>(pos, MatNodeType::OneMinus).get();
        else if (t == MatNodeType::Clamp) mn = flow.addNode<UnaryNode>(pos, MatNodeType::Clamp).get();
        else mn = flow.addNode<OutputNode>(pos).get();
        if (src && mn)
        {
            mn->texture = src->texture;
            mn->color[0] = src->color.x; mn->color[1] = src->color.y; mn->color[2] = src->color.z; mn->color[3] = src->color.w;
            mn->value = src->value;
            mn->op = src->op;
        }
        if (mn)
            mn->setStyle(nodeStyle);
        return mn;
    };

    std::unordered_map<int, MatFlowNode*> byId;
    for (const auto& n : initial.nodes)
        byId[n.id] = addNodeByType(n.type, ImVec2(n.x, n.y), &n);
    for (const auto& l : initial.links)
    {
        auto* fn = byId.count(l.fromNode) ? byId[l.fromNode] : nullptr;
        auto* tn = byId.count(l.toNode) ? byId[l.toNode] : nullptr;
        if (fn && tn && l.fromPin < (int)fn->outs.size() && l.toPin < (int)tn->ins.size())
            fn->outs[l.fromPin]->createLink(tn->ins[l.toPin]);
    }
    if (initial.nodes.empty())
        flow.addNode<OutputNode>(ImVec2(400, 100));

    std::vector<MaterialGraph> undoStack, redoStack;
    auto reloadFlow = [&](const MaterialGraph& g)
    {
        for (auto& [uid, node] : flow.getNodes())
        {
            auto* mn = dynamic_cast<MatFlowNode*>(node.get());
            if (!mn) continue;
            for (auto* p : mn->ins) p->deleteLink();
            for (auto* p : mn->outs) p->deleteLink();
        }
        flow.getNodes().clear();
        std::unordered_map<int, MatFlowNode*> map;
        for (const auto& n : g.nodes)
            map[n.id] = addNodeByType(n.type, ImVec2(n.x, n.y), &n);
        for (const auto& l : g.links)
        {
            auto* fn = map.count(l.fromNode) ? map[l.fromNode] : nullptr;
            auto* tn = map.count(l.toNode) ? map[l.toNode] : nullptr;
            if (fn && tn && l.fromPin < (int)fn->outs.size() && l.toPin < (int)tn->ins.size())
                fn->outs[l.fromPin]->createLink(tn->ins[l.toPin]);
        }
    };
    auto deleteNodeFlow = [&](ImFlow::BaseNode* node)
    {
        auto* mn = dynamic_cast<MatFlowNode*>(node);
        if (!mn) return;
        for (auto* p : mn->ins) p->deleteLink();
        for (auto* p : mn->outs) p->deleteLink();
        flow.getNodes().erase(node->getUID());
    };
    flow.rightClickPopUpContent([&](ImFlow::BaseNode* node)
    {
        auto* mn = dynamic_cast<MatFlowNode*>(node);
        if (!mn) return;
        if (ImGui::MenuItem("Duplicate"))
        {
            MatNode src;
            src.type = mn->type;
            src.texture = mn->texture;
            src.color = dm::float4(mn->color[0], mn->color[1], mn->color[2], mn->color[3]);
            src.value = mn->value;
            src.op = mn->op;
            addNodeByType(mn->type, ImVec2(mn->getPos().x + 40, mn->getPos().y + 40), &src);
            g_Revision++;
        }
        if (ImGui::MenuItem("Disconnect All"))
        {
            for (auto* p : mn->ins) p->deleteLink();
            for (auto* p : mn->outs) p->deleteLink();
            g_Revision++;
        }
        if (ImGui::MenuItem("Delete"))
        {
            deleteNodeFlow(node);
            g_Revision++;
        }
    });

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

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Material Editor", nullptr,
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::TextDisabled("%s", path.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Save"))
        {
            SaveToFile(GraphFromFlow(flow), path);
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
                    addNodeByType(types[i], flow.screen2grid(ImGui::GetIO().MousePos), nullptr);
                    g_Revision++;
                }
            }
            ImGui::EndPopup();
        }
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

        const MaterialGraph prevGraph = GraphFromFlow(flow);
        Json::StreamWriterBuilder wb;
        const std::string prevDump = Json::writeString(wb, SaveGraph(prevGraph));
        flow.update();
        const std::string curDump = Json::writeString(wb, SaveGraph(GraphFromFlow(flow)));
        if (curDump != prevDump)
        {
            undoStack.push_back(prevGraph);
            if (undoStack.size() > 64)
                undoStack.erase(undoStack.begin());
            redoStack.clear();
            g_Revision++;
        }
        if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z) && !undoStack.empty())
        {
            redoStack.push_back(GraphFromFlow(flow));
            reloadFlow(undoStack.back());
            undoStack.pop_back();
            g_Revision++;
        }
        else if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y) && !redoStack.empty())
        {
            undoStack.push_back(GraphFromFlow(flow));
            reloadFlow(redoStack.back());
            redoStack.pop_back();
            g_Revision++;
        }

        if (g_ClosePrompt)
            ImGui::OpenPopup("Unsaved changes");
        if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text("Keep changes to this material?");
            if (ImGui::Button("Keep", ImVec2(120, 0)))
            {
                SaveToFile(GraphFromFlow(flow), path);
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
            SaveToFile(GraphFromFlow(flow), path + ".live");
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
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
