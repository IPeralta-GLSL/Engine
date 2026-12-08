#include <donut/app/ApplicationBase.h>
#include <donut/app/DeviceManager.h>
#include <donut/app/Camera.h>
#include <donut/app/imgui_renderer.h>
#include <donut/core/log.h>
#include <donut/core/vfs/VFS.h>
#include <donut/ecs/Stage.h>
#include <donut/ecs/Attribute.h>
#include <donut/engine/ShaderFactory.h>
#include <donut/engine/ScriptSystem.h>
#include <nvrhi/utils.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <GLFW/glfw3.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "IconsFontAwesome6.h"

#define main rt_bindless_entry_main
#define WinMain rt_bindless_entry_winmain
#include "../../Donut-Samples/examples/rt_bindless/rt_bindless.cpp"
#undef main
#undef WinMain

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

using namespace donut;
using namespace donut::math;

namespace
{
    bool RayBox(const dm::float3& origin, const dm::float3& dir, const dm::float3& center, const dm::float3& half, float& tHit)
    {
        float tMin = 0.f;
        float tMax = 1e30f;
        for (int i = 0; i < 3; ++i)
        {
            const float o = origin[i], d = dir[i], c = center[i], h = half[i];
            if (std::abs(d) < 1e-8f)
            {
                if (o < c - h || o > c + h)
                    return false;
            }
            else
            {
                float t1 = (c - h - o) / d;
                float t2 = (c + h - o) / d;
                if (t1 > t2) std::swap(t1, t2);
                tMin = std::max(tMin, t1);
                tMax = std::min(tMax, t2);
                if (tMin > tMax)
                    return false;
            }
        }
        tHit = tMin;
        return true;
    }

    void ApplyTheme()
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
}

class EditorUI : public app::ImGui_Renderer
{
public:
    EditorUI(app::DeviceManager* deviceManager)
        : ImGui_Renderer(deviceManager)
        , m_Rt(deviceManager)
    {
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        ApplyTheme();
    }

    bool Init(std::shared_ptr<engine::ShaderFactory> shaderFactory)
    {
        if (!ImGui_Renderer::Init(shaderFactory))
            return false;


        m_Camera.LookAt(dm::float3(0.f, 3.f, 8.f), dm::float3(0.f, 1.f, 0.f));
        m_Camera.SetMoveSpeed(6.f);

        crashlog::Install();
        crashlog::Crumb("editor Init");
        m_RootDir = app::GetDirectoryWithExecutable().parent_path();
        m_WorkspaceRoot = m_RootDir.parent_path().parent_path() / "ThresholdProjects";
        std::error_code wsEc;
        std::filesystem::create_directories(m_WorkspaceRoot, wsEc);
        LoadRecent();
        if (const char* proj = getenv("THRESHOLD_PROJECT"))
        {
            const std::filesystem::path p(proj);
            if (std::filesystem::exists(p / "project.json"))
                ActivateProject(p);
        }
        m_StageFile = std::filesystem::path();
        m_BrowseDir = StagesDir();
        m_Scripts.SetSearchDir(ScriptsDir().generic_string());
        m_Scripts.SetHost({
            [this](const std::string& msg) { Log("[lua] " + msg); },
            [this](const std::string& name, float& x, float& y, float& z) -> bool {
                for (ecs::Prim prim : m_Stage.GetPrims())
                    if (prim.HasAttribute<ecs::NameAttribute>() && prim.GetAttribute<ecs::NameAttribute>().value == name &&
                        prim.HasAttribute<ecs::TransformAttribute>())
                    {
                        const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
                        x = t.translation.x; y = t.translation.y; z = t.translation.z;
                        return true;
                    }
                return false;
            },
            [this](const std::string& name, float x, float y, float z) {
                for (ecs::Prim prim : m_Stage.GetPrims())
                    if (prim.HasAttribute<ecs::NameAttribute>() && prim.GetAttribute<ecs::NameAttribute>().value == name &&
                        prim.HasAttribute<ecs::TransformAttribute>())
                    {
                        prim.GetAttribute<ecs::TransformAttribute>().translation = dm::float3(x, y, z);
                        return;
                    }
            },
            [this](int type, float x, float y, float z) { SpawnPrimitive(type, dm::float3(x, y, z)); }
        });
        RefreshContent();

        m_RtReady = m_Rt.Init(false, std::filesystem::path(), m_StageFile, false);
        if (m_RtReady)
        {
            m_Rt.m_UpdateWindowTitle = false;
            m_Rt.SetCmaa2Enabled(true);
            m_Rt.SetCameraRotateMouseButton(GLFW_MOUSE_BUTTON_RIGHT);
            m_Rt.SetNrdEnabled(m_NrdEnabled);
            m_Rt.SetShadowDenoiseEnabled(m_ShadowDenoiseEnabled);
            m_Rt.FrameCamera();
            RestoreAddedObjects();
            Log("RT viewport renderer ready (same render as engine)");
        }
        else
            Log("RT renderer unavailable - using proxy fallback");

        if (const char* startStage = getenv("RT_START_STAGE"))
            LoadStage(m_RootDir / startStage);

        m_Camera.SetRotateMouseButton(GLFW_MOUSE_BUTTON_RIGHT);

#ifdef DONUT_WITH_JOLT
        if (!ecs::AttributeRegistry::Get().IsRegistered("Jolt Physics"))
        {
            ecs::AttributeRegistry::Get().RegisterAttribute<ecs::JoltPhysicsAttribute>("Jolt Physics",
                [](const ecs::JoltPhysicsAttribute& a, Json::Value& out)
                {
                    out["isStatic"] = a.isStatic;
                    out["friction"] = a.friction;
                    out["restitution"] = a.restitution;
                },
                [](const Json::Value& in)
                {
                    ecs::JoltPhysicsAttribute a;
                    a.isStatic = in.get("isStatic", false).asBool();
                    a.friction = in.get("friction", 0.5f).asFloat();
                    a.restitution = in.get("restitution", 0.1f).asFloat();
                    return a;
                });
        }
#endif

        if (!ecs::AttributeRegistry::Get().IsRegistered("Primitive"))
        {
            ecs::AttributeRegistry::Get().RegisterAttribute<ecs::PrimitiveAttribute>("Primitive",
                [](const ecs::PrimitiveAttribute& a, Json::Value& out) { out["type"] = a.type; },
                [](const Json::Value& in) { ecs::PrimitiveAttribute a; a.type = in.get("type", 0).asInt(); return a; });
        }

        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (prim.HasAttribute<ecs::NameAttribute>() && prim.GetAttribute<ecs::NameAttribute>().value == "Curtains")
            {
                m_Hidden.insert(prim.GetEntity());
                if (m_RtReady)
                    m_Rt.SetCurtainsVisible(false);
            }
        }

        static const ImWchar iconRanges[] = { ICON_MIN_FA, ICON_MAX_16_FA, 0 };
        std::ifstream iconFontFile((m_RootDir / "media/fonts/fa-solid-900.ttf").string(), std::ios::binary);
        if (iconFontFile)
        {
            std::vector<char> iconFontData((std::istreambuf_iterator<char>(iconFontFile)), std::istreambuf_iterator<char>());
            auto iconFont = ImGui_Renderer::CreateFontFromMemory(iconFontData.data(), iconFontData.size(), 15.0f * 2.0f / 3.0f);
            iconFont->SetMerge(true);
            iconFont->SetGlyphRanges(iconRanges);
        }

        return true;
    }

    void Log(const std::string& message)
    {
        m_Log.push_back(message);
        if (m_Log.size() > 300)
            m_Log.erase(m_Log.begin());
        m_LogScroll = true;
    }

    void LoadStage(const std::filesystem::path& path)
    {
        crashlog::Crumb("editor LoadStage: " + path.generic_string());
        if (m_Stage.Load(path))
        {
            m_StageFile = path;
            m_Selected = entt::null;
            m_AddedObjects.clear();
            m_PrePlayTransforms.clear();
            m_UndoStack.clear();
            m_RedoStack.clear();
            m_Hidden.clear();
            m_LastSynced.clear();
            m_GizmoActive = 0;
            m_GizmoHover = 0;
            m_DragEntity = entt::null;
            if (m_RtReady)
            {
                m_Rt.LoadStageFile(path);
                RestoreAddedObjects();
                for (ecs::Prim prim : m_Stage.GetPrims())
                {
                    if (prim.HasAttribute<ecs::CameraAttribute>())
                    {
                        const auto& cam = prim.GetAttribute<ecs::CameraAttribute>();
                        m_Rt.SetCameraLookAt(cam.position, cam.target);
                        m_Rt.SetFovDegrees(cam.fovDegrees);
                        break;
                    }
                }
            }
            Log("Loaded stage: " + path.generic_string());
            RefreshContent();
        }
        else
        {
            Log("Failed to load stage: " + path.generic_string());
        }
    }

    void RestartWithStage(const std::filesystem::path& path)
    {
#ifndef _WIN32
        const std::string exe = (app::GetDirectoryWithExecutable() / "editor").generic_string();
        setenv("RT_START_STAGE", path.generic_string().c_str(), 1);
        execl(exe.c_str(), exe.c_str(), nullptr);
#endif
        LoadStage(path);
    }

    void SaveStage(const std::filesystem::path& path)
    {
        if (path.empty())
        {
            m_ShowSaveDialog = true;
            return;
        }
        if (m_Stage.Save(path))
        {
            m_StageFile = path;
            Log("Saved stage: " + path.generic_string());
        }
        else
        {
            Log("Failed to save stage: " + path.generic_string());
        }
    }

    void Play()
    {
        if (m_Playing)
        {
            m_Rt.SetAnimationsEnabled(false);
            m_Rt.SetPhysicsEnabled(false);
            for (const auto& [entity, saved] : m_PrePlayTransforms)
            {
                ecs::Prim prim(m_Stage.GetRegistry(), entity);
                if (prim.IsValid() && prim.HasAttribute<ecs::TransformAttribute>())
                    prim.GetAttribute<ecs::TransformAttribute>() = saved;
            }
            m_PrePlayTransforms.clear();
            SyncAddedObjects();
            for (const auto& [entity, objName] : m_AddedObjects)
            {
                ecs::Prim prim(m_Stage.GetRegistry(), entity);
                if (prim.IsValid() && prim.HasAttribute<ecs::TransformAttribute>())
                {
                    const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
                    m_Rt.SetPhysicsBodyTransform(objName, t.translation, t.rotation);
                }
            }
            m_Rt.SetCameraLookAt(m_PrevCamPos, m_PrevCamTarget);
            m_Scripts.Clear();
            m_Playing = false;
            Log("Stopped");
            return;
        }
        if (!m_StageFile.empty())
            SaveStage(m_StageFile);
        if (!RtActive())
            return;
        m_PrevCamPos = m_Rt.GetCameraPosition();
        m_PrevCamTarget = m_Rt.GetCameraTarget();
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (prim.HasAttribute<ecs::CameraAttribute>())
            {
                const auto& cam = prim.GetAttribute<ecs::CameraAttribute>();
                m_Rt.SetCameraLookAt(cam.position, cam.target);
                break;
            }
        }
        for (const auto& [entity, objName] : m_AddedObjects)
        {
            ecs::Prim prim(m_Stage.GetRegistry(), entity);
            if (prim.IsValid() && prim.HasAttribute<ecs::TransformAttribute>())
            {
                const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
                m_PrePlayTransforms[entity] = t;
                m_Rt.SetPhysicsBodyTransform(objName, t.translation, t.rotation);
            }
        }
        m_Rt.SetAnimationsEnabled(true);
        m_Rt.SetPhysicsEnabled(true);
        m_Scripts.Clear();
        m_Scripts.SetSearchDir(ScriptsDir().generic_string());
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (prim.HasAttribute<ecs::ScriptAttribute>())
            {
                const auto& s = prim.GetAttribute<ecs::ScriptAttribute>();
                if (!s.path.empty())
                    m_Scripts.Load(uint32_t(prim.GetEntity()), s.path);
            }
        }
        m_Playing = true;
        Log("Playing in viewport");
    }

    bool RtActive() const
    {
        return m_RtReady && m_RtEnabled;
    }

    void SetRtEnabled(bool enabled)
    {
        if (enabled == m_RtEnabled)
            return;
        if (enabled)
        {
            m_Rt.SetCameraLookAt(m_Camera.GetPosition(), m_Camera.GetPosition() + m_Camera.GetDir());
            Log("Ray tracing enabled");
        }
        else
        {
            m_Camera.LookAt(m_Rt.GetCameraPosition(), m_Rt.GetCameraTarget());
            Log("Ray tracing disabled");
        }
        m_RtEnabled = enabled;
        log::info("Viewport ray tracing %s", enabled ? "enabled" : "disabled");
    }

    void RefreshContent()
    {
        m_Archtypes.clear();
        m_Models.clear();
        std::error_code ec;
        const std::filesystem::path archDir = m_ProjectRoot.empty() ? m_RootDir / "archtypes" : m_ProjectRoot / "archtypes";
        if (std::filesystem::exists(archDir, ec))
        {
            for (const auto& entry : std::filesystem::directory_iterator(archDir, ec))
                if (entry.is_regular_file() && entry.path().extension() == ".archtype")
                    m_Archtypes.push_back(entry.path());
        }
        const std::filesystem::path mediaDir = AssetsDir();
        if (std::filesystem::exists(mediaDir, ec))
        {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(mediaDir, ec))
            {
                if (!entry.is_regular_file())
                    continue;
                const auto ext = entry.path().extension();
                if (ext == ".gltf" || ext == ".glb")
                    m_Models.push_back(entry.path());
            }
        }
        std::sort(m_Archtypes.begin(), m_Archtypes.end());
        std::sort(m_Models.begin(), m_Models.end());
    }

    bool KeyboardUpdate(int key, int scancode, int action, int mods) override
    {
        const bool imguiConsumed = ImGui_Renderer::KeyboardUpdate(key, scancode, action, mods);
        if (ImGui::GetIO().WantCaptureKeyboard)
            return true;
        if (action == GLFW_PRESS && (mods & GLFW_MOD_CONTROL) && !m_Playing)
        {
            if (key == GLFW_KEY_Z) { Undo(); return true; }
            if (key == GLFW_KEY_Y) { Redo(); return true; }
            if (key == GLFW_KEY_S) { SaveStage(m_StageFile); return true; }
            if (key == GLFW_KEY_O) { m_ShowOpenDialog = true; return true; }
            if (key == GLFW_KEY_D) { DuplicateSelected(); return true; }
        }
        if (action == GLFW_PRESS && !m_Playing && !(mods & GLFW_MOD_CONTROL))
        {
            if (key == GLFW_KEY_DELETE || key == GLFW_KEY_BACKSPACE) { RequestConfirm("remove", {}); return true; }
            if (key == GLFW_KEY_F) { FrameSelected(); return true; }
            if (key == GLFW_KEY_ESCAPE) { m_Selected = entt::null; return true; }
            if (key == GLFW_KEY_T) { m_GizmoLocal = !m_GizmoLocal; return true; }
        }
        if (key == GLFW_KEY_F8 && action == GLFW_PRESS && m_RtReady && !m_Playing)
        {
            SetRtEnabled(!m_RtEnabled);
            return true;
        }
        if (m_ViewportHovered || m_ViewportFocused)
        {
            if (RtActive())
                m_Rt.KeyboardUpdate(key, scancode, action, mods);
            else
                m_Camera.KeyboardUpdate(key, scancode, action, mods);
            return true;
        }
        return imguiConsumed;
    }

    bool MousePosUpdate(double xpos, double ypos) override
    {
        const bool imguiConsumed = ImGui_Renderer::MousePosUpdate(xpos, ypos);
        if (ImGui::GetIO().WantCaptureMouse)
            return true;
        if (m_ViewportHovered)
        {
            if (m_GizmoHover == 0 && m_GizmoActive == 0)
            {
                if (RtActive())
                    m_Rt.MousePosUpdate(xpos, ypos);
                else
                    m_Camera.MousePosUpdate(xpos, ypos);
            }
            return true;
        }
        return imguiConsumed;
    }

    bool MouseButtonUpdate(int button, int action, int mods) override
    {
        const bool imguiConsumed = ImGui_Renderer::MouseButtonUpdate(button, action, mods);
        if (ImGui::GetIO().WantCaptureMouse)
            return true;
        if (m_ViewportHovered)
        {
            if (button == 0 && action == 1 && m_GizmoHover == 0 && m_GizmoActive == 0)
                PickAtMouse();
            if (m_GizmoHover == 0 && m_GizmoActive == 0)
            {
                if (RtActive())
                    m_Rt.MouseButtonUpdate(button, action, mods);
                else
                    m_Camera.MouseButtonUpdate(button, action, mods);
            }
            return true;
        }
        return imguiConsumed;
    }

    void BackBufferResizing() override
    {
        ImGui_Renderer::BackBufferResizing();
    }

    bool JoystickAxisUpdate(int axis, float value) override
    {
        if (axis >= 0 && axis < 6)
            m_PadAxes[axis] = value;
        return false;
    }

    bool JoystickButtonUpdate(int button, bool pressed) override
    {
        if (button >= 0 && button < 16)
            m_PadButtons[button] = pressed;
        return false;
    }

    void Animate(float deltaT) override
    {
        if (m_Playing)
            m_Scripts.Update(deltaT);
        PollMaterialAssets();
        if (RtActive())
            m_Rt.Animate(deltaT);
        else
            m_Camera.Animate(deltaT);

        const float lt = (m_PadAxes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] + 1.f) * 0.5f;
        const float rt = (m_PadAxes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] + 1.f) * 0.5f;
        const float upDown = rt - lt;
        const float speed = m_PadButtons[GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER] ? 3.f : 1.f;
        if (RtActive())
            m_Rt.GamepadUpdate(m_PadAxes[0], m_PadAxes[1], m_PadAxes[2], m_PadAxes[3], upDown, speed, deltaT);
        else
            m_Camera.GamepadUpdate(m_PadAxes[0], m_PadAxes[1], m_PadAxes[2], m_PadAxes[3], upDown, speed, deltaT);

        m_TitleTimer += deltaT;
        if (m_TitleTimer >= 0.5f)
        {
            m_TitleTimer = 0.f;
            GetDeviceManager()->SetInformativeWindowTitle("Threshold Engine Editor", true, nullptr);
        }

        ImGui_Renderer::Animate(deltaT);
    }

    void Render(nvrhi::IFramebuffer* framebuffer) override
    {
        if (m_Playing && RtActive())
        {
            m_Rt.StepPhysics(1.f / 60.f);
            for (const auto& [entity, objName] : m_AddedObjects)
            {
                ecs::Prim prim(m_Stage.GetRegistry(), entity);
                if (!prim.IsValid() || !prim.HasAttribute<ecs::TransformAttribute>())
                    continue;
                dm::float3 pos;
                dm::float4 rot;
                if (m_Rt.GetPhysicsBodyTransform(objName, pos, rot))
                {
                    auto& t = prim.GetAttribute<ecs::TransformAttribute>();
                    t.translation = pos;
                    t.rotation = rot;
                }
            }
        }
        SyncAddedObjects();
        if (RtActive())
            m_Rt.Render(framebuffer);
        else
            m_Rt.RenderRasterized(framebuffer, m_Camera.GetWorldToViewMatrix());
        ImGui_Renderer::Render(framebuffer);
    }

protected:
    void GetProxy(ecs::Prim prim, dm::float3& translation, dm::quaternion<float>& rotation, dm::float3& size, dm::float4& color)
    {
        translation = dm::float3(0.f);
        rotation = dm::quaternion<float>(0.f, 0.f, 0.f, 1.f);
        dm::float3 scaling = dm::float3(1.f);
        if (prim.HasAttribute<ecs::TransformAttribute>())
        {
            const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
            translation = t.translation;
            rotation = dm::quaternion<float>(t.rotation.x, t.rotation.y, t.rotation.z, t.rotation.w);
            scaling = t.scaling;
        }

        color = dm::float4(0.7f, 0.7f, 0.7f, 1.f);
        size = dm::float3(0.3f);

        if (prim.HasAttribute<ecs::ModelAttribute>())
        {
            color = dm::float4(0.45f, 0.55f, 0.75f, 1.f);
            size = scaling;
        }
        else if (prim.HasAttribute<ecs::CameraAttribute>())
        {
            translation = prim.GetAttribute<ecs::CameraAttribute>().position;
            color = dm::float4(0.3f, 0.8f, 0.4f, 1.f);
            size = dm::float3(0.3f, 0.3f, 0.6f);
        }
        else if (prim.HasAttribute<ecs::DirectionalLightAttribute>())
        {
            color = dm::float4(0.95f, 0.8f, 0.3f, 1.f);
            size = dm::float3(0.35f);
        }
        else if (prim.HasAttribute<ecs::SkyAttribute>())
        {
            color = dm::float4(0.3f, 0.5f, 0.9f, 1.f);
            size = dm::float3(0.25f);
        }

        if (prim.GetEntity() == m_Selected)
            color = dm::float4(1.f, 0.55f, 0.15f, 1.f);
    }

    void PickAtMouse()
    {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float ndcX = (mouse.x / std::max(display.x, 1.f)) * 2.f - 1.f;
        const float ndcY = 1.f - (mouse.y / std::max(display.y, 1.f)) * 2.f;
        const float aspect = display.x / std::max(display.y, 1.f);
        const dm::float4x4 proj = perspProjD3DStyleReverse(m_Rt.GetFovRadians(), aspect, 0.1f);
        const dm::float4x4 viewProj = affineToHomogeneous(RtActive() ? m_Rt.GetCameraWorldToView() : m_Camera.GetWorldToViewMatrix()) * proj;
        const dm::float4x4 inv = inverse(viewProj);

        dm::float4 nearH = inv * dm::float4(ndcX, ndcY, 1.f, 1.f);
        dm::float4 farH = inv * dm::float4(ndcX, ndcY, 0.f, 1.f);
        const dm::float3 nearP = dm::float3(nearH.x / nearH.w, nearH.y / nearH.w, nearH.z / nearH.w);
        const dm::float3 farP = dm::float3(farH.x / farH.w, farH.y / farH.w, farH.z / farH.w);
        const dm::float3 dir = normalize(farP - nearP);

        float bestT = 1e30f;
        entt::entity best = entt::null;
        if (RtActive())
        {
            const std::string modelName = m_Rt.PickModelName(nearP, dir);
            if (!modelName.empty())
            {
                for (ecs::Prim prim : m_Stage.GetPrims())
                {
                    if (prim.HasAttribute<ecs::NameAttribute>() && prim.GetAttribute<ecs::NameAttribute>().value == modelName)
                    {
                        best = prim.GetEntity();
                        break;
                    }
                }
            }
        }
        if (best == entt::null)
        {
            for (ecs::Prim prim : m_Stage.GetPrims())
            {
                if (m_Hidden.count(prim.GetEntity()))
                    continue;
                dm::float3 t, s; dm::quaternion<float> r; dm::float4 c;
                GetProxy(prim, t, r, s, c);
                float hit;
                if (RayBox(nearP, dir, t, s, hit) && hit < bestT)
                {
                    bestT = hit;
                    best = prim.GetEntity();
                }
            }
        }
        m_Selected = best;
        if (best != entt::null)
            Log("Selected prim #" + std::to_string(uint32_t(best)));
    }

    dm::float3 GetPlacementPosition() const
    {
        const dm::float3 camPos = m_Rt.GetCameraPosition();
        const dm::float3 dir = m_Rt.GetCameraTarget() - camPos;
        return camPos + dm::normalize(dir) * 3.f;
    }

    void AddPrimitiveToStage(int type, const char* name)
    {
        if (!m_RtReady)
            return;
        const dm::float3 pos = GetPlacementPosition();
        const std::string objName = m_Rt.AddPrimitive(type, pos);
        ecs::Prim prim = m_Stage.CreatePrim();
        prim.AddAttribute<ecs::NameAttribute>().value = objName;
        prim.AddAttribute<ecs::TransformAttribute>().translation = pos;
        prim.AddAttribute<ecs::PrimitiveAttribute>().type = type;
        m_AddedObjects[prim.GetEntity()] = objName;
        m_Selected = prim.GetEntity();
        Log(std::string("Added ") + name);
    }

    void SpawnPrimitive(int type, const dm::float3& pos)
    {
        if (!m_RtReady)
            return;
        const std::string objName = m_Rt.AddPrimitive(type, pos);
        ecs::Prim prim = m_Stage.CreatePrim();
        prim.AddAttribute<ecs::NameAttribute>().value = objName;
        prim.AddAttribute<ecs::TransformAttribute>().translation = pos;
        prim.AddAttribute<ecs::PrimitiveAttribute>().type = type;
        m_AddedObjects[prim.GetEntity()] = objName;
    }

    void AddLightToStage(bool directional)
    {
        if (!m_RtReady)
            return;
        const dm::float3 pos = GetPlacementPosition();
        ecs::Prim prim = m_Stage.CreatePrim();
        std::string objName;
        if (directional)
        {
            objName = m_Rt.AddDirectionalLight(dm::float3(0.3f, -1.f, 0.2f));
            prim.AddAttribute<ecs::NameAttribute>().value = objName;
            prim.AddAttribute<ecs::DirectionalLightAttribute>();
        }
        else
        {
            objName = m_Rt.AddPointLight(pos);
            prim.AddAttribute<ecs::NameAttribute>().value = objName;
            prim.AddAttribute<ecs::TagAttribute>().value = "PointLight";
        }
        prim.AddAttribute<ecs::TransformAttribute>().translation = pos;
        m_AddedObjects[prim.GetEntity()] = objName;
        m_Selected = prim.GetEntity();
        Log(directional ? "Added Directional Light" : "Added Point Light");
    }

    void RemoveSelected()
    {
        if (m_Selected == entt::null)
            return;
        ecs::Prim prim(m_Stage.GetRegistry(), m_Selected);
        if (prim.IsValid())
        {
            if (prim.HasAttribute<ecs::NameAttribute>())
            {
                const std::string name = prim.GetAttribute<ecs::NameAttribute>().value;
                if (prim.HasAttribute<ecs::ModelAttribute>())
                    m_Rt.SetModelVisible(name, false);
                else
                    m_Rt.RemoveObject(name);
            }
            m_AddedObjects.erase(m_Selected);
            m_PrePlayTransforms.erase(m_Selected);
            m_Hidden.erase(m_Selected);
            m_Stage.GetRegistry().destroy(m_Selected);
        }
        m_Selected = entt::null;
        m_GizmoActive = 0;
        m_GizmoHover = 0;
        Log("Removed prim");
    }

    void DuplicateSelected()
    {
        if (m_Selected == entt::null)
            return;
        ecs::Prim src(m_Stage.GetRegistry(), m_Selected);
        if (!src.IsValid())
            return;
        ecs::Prim dst = m_Stage.CreatePrim();
        auto& reg = m_Stage.GetRegistry();
        const entt::entity s = src.GetEntity(), d = dst.GetEntity();
        if (src.HasAttribute<ecs::NameAttribute>()) dst.AddAttribute<ecs::NameAttribute>() = src.GetAttribute<ecs::NameAttribute>();
        if (src.HasAttribute<ecs::TagAttribute>()) dst.AddAttribute<ecs::TagAttribute>() = src.GetAttribute<ecs::TagAttribute>();
        if (src.HasAttribute<ecs::TransformAttribute>()) dst.AddAttribute<ecs::TransformAttribute>() = src.GetAttribute<ecs::TransformAttribute>();
        if (src.HasAttribute<ecs::ModelAttribute>()) dst.AddAttribute<ecs::ModelAttribute>() = src.GetAttribute<ecs::ModelAttribute>();
        if (src.HasAttribute<ecs::CameraAttribute>()) dst.AddAttribute<ecs::CameraAttribute>() = src.GetAttribute<ecs::CameraAttribute>();
        if (src.HasAttribute<ecs::DirectionalLightAttribute>()) dst.AddAttribute<ecs::DirectionalLightAttribute>() = src.GetAttribute<ecs::DirectionalLightAttribute>();
        if (src.HasAttribute<ecs::SkyAttribute>()) dst.AddAttribute<ecs::SkyAttribute>() = src.GetAttribute<ecs::SkyAttribute>();
        if (src.HasAttribute<ecs::PrimitiveAttribute>()) dst.AddAttribute<ecs::PrimitiveAttribute>() = src.GetAttribute<ecs::PrimitiveAttribute>();
        if (src.HasAttribute<ecs::JoltPhysicsAttribute>()) dst.AddAttribute<ecs::JoltPhysicsAttribute>() = src.GetAttribute<ecs::JoltPhysicsAttribute>();
        (void)reg;
        if (dst.HasAttribute<ecs::TransformAttribute>())
            dst.GetAttribute<ecs::TransformAttribute>().translation += dm::float3(1.f, 0.f, 0.f);
        if (dst.HasAttribute<ecs::NameAttribute>())
            dst.GetAttribute<ecs::NameAttribute>().value += "_copy";
        m_Selected = dst.GetEntity();
        m_Dirty = true;
        Log("Duplicated prim");
    }

    void FrameSelected()
    {
        dm::float3 target(0.f);
        if (m_Selected != entt::null)
        {
            ecs::Prim prim(m_Stage.GetRegistry(), m_Selected);
            if (prim.IsValid() && prim.HasAttribute<ecs::TransformAttribute>())
                target = prim.GetAttribute<ecs::TransformAttribute>().translation;
        }
        else
            target = m_Rt.GetSceneCenter();
        const dm::float3 pos = target + dm::float3(0.f, 2.f, -6.f);
        m_Rt.SetCameraLookAt(pos, target);
        if (!m_RtEnabled)
            m_Camera.LookAt(pos, target);
    }

    void RequestConfirm(const std::string& action, const std::filesystem::path& path)
    {
        if (!m_Dirty)
        {
            if (action == "load") RestartWithStage(path);
            else if (action == "reload") RestartWithStage(m_StageFile);
            else if (action == "remove") RemoveSelected();
            return;
        }
        m_ConfirmAction = action;
        m_ConfirmPath = path;
    }

    void DrawConfirmDialog()
    {
        if (m_ConfirmAction.empty())
            return;
        ImGui::OpenPopup("Unsaved changes");
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::Text("Discard unsaved changes and %s?", m_ConfirmAction.c_str());
            if (ImGui::Button("Discard", ImVec2(120, 0)))
            {
                const std::string action = m_ConfirmAction;
                const std::filesystem::path path = m_ConfirmPath;
                m_ConfirmAction.clear();
                m_Dirty = false;
                ImGui::CloseCurrentPopup();
                if (action == "load") RestartWithStage(path);
                else if (action == "reload") RestartWithStage(m_StageFile);
                else if (action == "remove") RemoveSelected();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120, 0)))
            {
                m_ConfirmAction.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    void LoadRecent()
    {
        m_RecentProjects.clear();
        std::ifstream in(m_WorkspaceRoot / ".threshold_recent");
        std::string line;
        while (std::getline(in, line))
            if (!line.empty())
                m_RecentProjects.push_back(line);
    }

    void SaveRecent()
    {
        std::error_code ec;
        std::filesystem::create_directories(m_WorkspaceRoot, ec);
        std::ofstream out(m_WorkspaceRoot / ".threshold_recent");
        for (const auto& p : m_RecentProjects)
            out << p.generic_string() << "\n";
    }

    void AddRecent(const std::filesystem::path& p)
    {
        m_RecentProjects.erase(std::remove(m_RecentProjects.begin(), m_RecentProjects.end(), p), m_RecentProjects.end());
        m_RecentProjects.insert(m_RecentProjects.begin(), p);
        if (m_RecentProjects.size() > 8)
            m_RecentProjects.resize(8);
        SaveRecent();
    }

    void ActivateProject(const std::filesystem::path& root)
    {
        m_ProjectRoot = root;
        m_ProjectName = root.filename().generic_string();
        m_BrowseDir = StagesDir();
        m_Scripts.SetSearchDir(ScriptsDir().generic_string());
        AddRecent(root);
        RefreshContent();
        m_LauncherActive = false;
        Log("Project: " + m_ProjectName);
    }

    std::filesystem::path MaterialAssetPath(const std::string& model, const std::string& mat) const
    {
        const std::filesystem::path base = m_ProjectRoot.empty() ? m_RootDir : m_ProjectRoot;
        return base / "assets" / "materials" / (model + "_" + mat + ".material");
    }

    void EditMaterial(const std::string& model, const std::string& mat)
    {
        const auto path = MaterialAssetPath(model, mat);
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (!std::filesystem::exists(path, ec))
        {
            donut::engine::MaterialGraph g;
            g.name = mat;
            donut::engine::MatNode out;
            out.id = g.nextId++;
            out.type = donut::engine::MatNodeType::Output;
            out.x = 420; out.y = 120;
            const auto mats = m_Rt.GetModelMaterials(model);
            for (const auto& m : mats)
            {
                if (m.name != mat)
                    continue;
                out.defRoughness = m.roughness;
                out.defMetalness = m.metalness;
                out.defBaseColor = dm::float4(m.baseColor.x, m.baseColor.y, m.baseColor.z, 1.f);
                const std::filesystem::path rootDir = app::GetDirectoryWithExecutable().parent_path();
                auto addTex = [&](const std::string& full, int pin, float y)
                {
                    if (full.empty())
                        return;
                    donut::engine::MatNode t;
                    t.id = g.nextId++;
                    t.type = donut::engine::MatNodeType::Texture;
                    t.x = 100; t.y = y;
                    t.texture = std::filesystem::relative(full, rootDir).generic_string();
                    g.nodes.push_back(t);
                    donut::engine::MatLink l;
                    l.id = g.nextId++;
                    l.fromNode = t.id; l.fromPin = 0;
                    l.toNode = out.id; l.toPin = pin;
                    g.links.push_back(l);
                };
                addTex(m.texture, 0, 100);
                addTex(m.normalTexture, 3, 300);
                break;
            }
            g.nodes.push_back(out);
            std::ofstream os(path);
            Json::StreamWriterBuilder writer;
            os << Json::writeString(writer, donut::engine::SaveGraph(g));
            os.close();
        }
        const std::string exe = (app::GetDirectoryWithExecutable() / "material_editor").generic_string();
        const std::string cmd = "\"" + exe + "\" \"" + path.generic_string() + "\" &";
        std::system(cmd.c_str());
        MaterialAssetRef ref;
        ref.model = model;
        ref.mat = mat;
        ref.time = std::filesystem::last_write_time(path, ec);
        m_MaterialAssets[path.generic_string()] = ref;
    }

    void PollMaterialAssets()
    {
        for (auto& [path, ref] : m_MaterialAssets)
        {
            std::error_code ec;
            const std::string livePath = path + ".live";
            const auto liveNow = std::filesystem::last_write_time(livePath, ec);
            const bool liveExists = !ec;
            auto applyFile = [&](const std::string& p)
            {
                std::ifstream in(p);
                if (!in.good())
                    return;
                Json::Value root;
                Json::CharReaderBuilder builder;
                std::string errs;
                if (!Json::parseFromStream(builder, in, &root, &errs))
                    return;
                m_Rt.ApplyMaterialGraph(ref.mat, donut::engine::LoadGraph(root));
            };
            if (liveExists)
            {
                if (liveNow != ref.liveTime)
                {
                    ref.liveTime = liveNow;
                    ref.hadLive = true;
                    applyFile(livePath);
                }
            }
            else if (ref.hadLive)
            {
                ref.hadLive = false;
                applyFile(path);
                Log("Reverted material: " + ref.mat);
            }
            else
            {
                const auto now = std::filesystem::last_write_time(path, ec);
                if (!ec && now != ref.time)
                {
                    ref.time = now;
                    applyFile(path);
                    Log("Applied material graph: " + ref.mat);
                }
            }
        }
    }

    void SyncAddedObjects()
    {
        if (!m_RtReady)
            return;
        for (const auto& [entity, objName] : m_AddedObjects)
        {
            ecs::Prim prim(m_Stage.GetRegistry(), entity);
            if (!prim.IsValid() || !prim.HasAttribute<ecs::TransformAttribute>())
                continue;
            const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
            m_Rt.SetObjectTransform(objName, t.translation, t.rotation, t.scaling);
        }
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (!prim.HasAttribute<ecs::ModelAttribute>() || !prim.HasAttribute<ecs::TransformAttribute>() || !prim.HasAttribute<ecs::NameAttribute>())
                continue;
            const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
            const std::string name = prim.GetAttribute<ecs::NameAttribute>().value;
            auto it = m_LastSynced.find(name);
            bool changed = (it == m_LastSynced.end());
            if (!changed)
            {
                const auto& b = it->second;
                changed = b.translation.x != t.translation.x || b.translation.y != t.translation.y || b.translation.z != t.translation.z
                    || b.rotation.x != t.rotation.x || b.rotation.y != t.rotation.y || b.rotation.z != t.rotation.z || b.rotation.w != t.rotation.w
                    || b.scaling.x != t.scaling.x || b.scaling.y != t.scaling.y || b.scaling.z != t.scaling.z;
            }
            if (changed)
            {
                m_Rt.SetModelTransform(name, t.translation, t.rotation, t.scaling);
                m_LastSynced[name] = t;
            }
        }
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (prim.HasAttribute<ecs::CameraAttribute>())
            {
                m_Rt.SetFovDegrees(prim.GetAttribute<ecs::CameraAttribute>().fovDegrees);
                break;
            }
        }
    }

    void ApplyPhysicsAttribute(ecs::Prim prim)
    {
        auto objIt = m_AddedObjects.find(prim.GetEntity());
        if (objIt == m_AddedObjects.end() || !prim.HasAttribute<ecs::JoltPhysicsAttribute>() || !prim.HasAttribute<ecs::TransformAttribute>())
            return;
        const auto& phys = prim.GetAttribute<ecs::JoltPhysicsAttribute>();
        const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
        m_Rt.RemovePhysicsBody(objIt->second);
        m_Rt.CreatePhysicsBody(objIt->second, t.translation, phys.isStatic, phys.friction, phys.restitution);
    }

    void RemovePhysicsForObject(ecs::Prim prim)
    {
        auto objIt = m_AddedObjects.find(prim.GetEntity());
        if (objIt != m_AddedObjects.end())
            m_Rt.RemovePhysicsBody(objIt->second);
    }

    void RestoreAddedObjects()
    {
        if (!m_RtReady)
            return;
        crashlog::Crumb("RestoreAddedObjects: " + std::to_string(m_Stage.GetPrimCount()) + " prims");
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (!prim.HasAttribute<ecs::TransformAttribute>())
                continue;
            const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
            if (prim.HasAttribute<ecs::PrimitiveAttribute>())
            {
                const auto& p = prim.GetAttribute<ecs::PrimitiveAttribute>();
                const std::string objName = m_Rt.AddPrimitive(p.type, t.translation);
                prim.AddAttribute<ecs::NameAttribute>().value = objName;
                m_AddedObjects[prim.GetEntity()] = objName;
                if (prim.HasAttribute<ecs::JoltPhysicsAttribute>())
                    ApplyPhysicsAttribute(prim);
            }
            else if (prim.HasAttribute<ecs::TagAttribute>() && prim.GetAttribute<ecs::TagAttribute>().value == "PointLight")
            {
                const std::string objName = m_Rt.AddPointLight(t.translation);
                prim.AddAttribute<ecs::NameAttribute>().value = objName;
                m_AddedObjects[prim.GetEntity()] = objName;
            }
            else if (prim.HasAttribute<ecs::DirectionalLightAttribute>() && prim.HasAttribute<ecs::NameAttribute>() &&
                     prim.GetAttribute<ecs::NameAttribute>().value.rfind("DirectionalLight_", 0) == 0)
            {
                const auto& l = prim.GetAttribute<ecs::DirectionalLightAttribute>();
                const std::string objName = m_Rt.AddDirectionalLight(l.direction, l.color, l.irradiance);
                prim.AddAttribute<ecs::NameAttribute>().value = objName;
                m_AddedObjects[prim.GetEntity()] = objName;
            }
        }
    }

    void buildUI() override
    {
        if (ImGui::BeginMainMenuBar())
        {
            if (ImGui::BeginMenu(ICON_FA_FILE " File"))
            {
                if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN " Open Stage..."))
                    m_ShowOpenDialog = true;
                if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK " Save Stage"))
                    SaveStage(m_StageFile);
                if (ImGui::MenuItem(ICON_FA_FLOPPY_DISK " Save As..."))
                    m_ShowSaveDialog = true;
                if (ImGui::MenuItem(ICON_FA_ROTATE " Reload"))
                    RequestConfirm("reload", {});
                ImGui::Separator();
                if (ImGui::MenuItem(ICON_FA_PLAY " Play"))
                    Play();
                ImGui::EndMenu();
            }
        if (ImGui::MenuItem(m_Playing ? (ICON_FA_STOP " Stop") : (ICON_FA_PLAY " Play")))
            Play();
        if (ImGui::BeginMenu(ICON_FA_PLUS " Add"))
        {
            if (ImGui::BeginMenu(ICON_FA_LIGHTBULB " Lights"))
            {
                if (ImGui::MenuItem("Point Light"))
                    AddLightToStage(false);
                if (ImGui::MenuItem("Directional Light"))
                    AddLightToStage(true);
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(ICON_FA_CUBE " Primitives"))
            {
                if (ImGui::MenuItem("Cube"))
                    AddPrimitiveToStage(0, "Cube");
                if (ImGui::MenuItem("Sphere"))
                    AddPrimitiveToStage(1, "Sphere");
                if (ImGui::MenuItem("Plane"))
                    AddPrimitiveToStage(2, "Plane");
                if (ImGui::MenuItem("Cylinder"))
                    AddPrimitiveToStage(3, "Cylinder");
                if (ImGui::MenuItem("Cone"))
                    AddPrimitiveToStage(4, "Cone");
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(ICON_FA_LIGHTBULB " Render"))
            {
                if (ImGui::MenuItem("Ray Tracing", nullptr, m_RtEnabled, m_RtReady && !m_Playing))
                    SetRtEnabled(!m_RtEnabled);
                ImGui::Separator();
                if (ImGui::MenuItem("SSAO", nullptr, &m_SsaoEnabled, m_RtEnabled))
                    m_Rt.SetSsaoEnabled(m_SsaoEnabled);
                if (ImGui::MenuItem("NRD (ReBLUR/SIGMA)", nullptr, &m_NrdEnabled, m_RtEnabled))
                    m_Rt.SetNrdEnabled(m_NrdEnabled);
                if (ImGui::MenuItem("FFX Shadow Denoise", nullptr, &m_ShadowDenoiseEnabled, m_RtEnabled && !m_NrdEnabled))
                    m_Rt.SetShadowDenoiseEnabled(m_ShadowDenoiseEnabled);
                if (ImGui::MenuItem("Bloom", nullptr, &m_BloomEnabled, m_RtEnabled))
                    m_Rt.SetBloomEnabled(m_BloomEnabled);
                if (ImGui::MenuItem("Tone Mapping", nullptr, &m_ToneMappingEnabled, m_RtEnabled))
                    m_Rt.SetToneMappingEnabled(m_ToneMappingEnabled);
                if (ImGui::MenuItem("CMAA2 (AA)", nullptr, &m_Cmaa2Enabled, m_RtEnabled))
                    m_Rt.SetCmaa2Enabled(m_Cmaa2Enabled);
                ImGui::Separator();
                ImGui::MenuItem("Local Space (T)", nullptr, &m_GizmoLocal);
                ImGui::Separator();
                if (ImGui::MenuItem("FSR 3.1 Upscale", nullptr, &m_FsrEnabled, m_RtEnabled))
                    m_Rt.SetFsrEnabled(m_FsrEnabled);
                if (m_FsrEnabled && m_RtEnabled)
                {
                    if (ImGui::SliderFloat("FSR Render Scale", &m_FsrRenderScale, 0.25f, 1.f, "%.2f"))
                        m_Rt.SetFsrRenderScale(m_FsrRenderScale);
                    if (ImGui::SliderFloat("FSR Sharpness", &m_FsrSharpness, 0.f, 1.f, "%.2f"))
                        m_Rt.SetFsrSharpness(m_FsrSharpness);
                }
                ImGui::EndMenu();
            }
            ImGui::TextDisabled("|  %s  |  %zu prims", m_Stage.GetName().c_str(), m_Stage.GetPrimCount());
            ImGui::EndMainMenuBar();
        }

        ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGuiID dock = ImGui::DockSpaceOverViewport(viewport->ID, nullptr, ImGuiDockNodeFlags_PassthruCentralNode);

        if (!m_DockInitialized)
        {
            m_DockInitialized = true;
            ImGui::DockBuilderRemoveNode(dock);
            ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dock, viewport->WorkSize);
            ImGuiID right, bottom, center;
            ImGui::DockBuilderSplitNode(dock, ImGuiDir_Right, 0.26f, &right, &dock);
            ImGuiID rightTop, rightBottom;
            ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.5f, &rightBottom, &rightTop);
            ImGui::DockBuilderSplitNode(dock, ImGuiDir_Down, 0.25f, &bottom, &dock);
            center = dock;
            ImGuiID bottomLeft, bottomRight;
            ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Left, 0.5f, &bottomLeft, &bottomRight);
            ImGui::DockBuilderDockWindow("Stage", rightTop);
            ImGui::DockBuilderDockWindow("Attribute", rightBottom);
            ImGui::DockBuilderDockWindow("Content", bottomLeft);
            ImGui::DockBuilderDockWindow("Console", bottomRight);
            ImGui::DockBuilderFinish(dock);
        }

        DrawStagePanel();
        DrawAttributePanel();
        DrawContentPanel();
        DrawConsolePanel();

        if (RtActive() && !m_Playing)
        {
            DrawEditorGizmo();
            DrawViewportIcons();
        }
        if (!m_Playing)
            DrawViewportOverlays();

        ImGuiViewport* mainVp = ImGui::GetMainViewport();
        ImGuiDockNode* centralNode = ImGui::DockBuilderGetCentralNode(dock);
        if (centralNode)
        {
            m_ViewportPos = centralNode->Pos;
            m_ViewportSize = centralNode->Size;
        }
        else
        {
            m_ViewportPos = mainVp->WorkPos;
            m_ViewportSize = mainVp->WorkSize;
        }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const bool overWork = mouse.x >= mainVp->WorkPos.x && mouse.y >= mainVp->WorkPos.y &&
            mouse.x <= mainVp->WorkPos.x + mainVp->WorkSize.x && mouse.y <= mainVp->WorkPos.y + mainVp->WorkSize.y;
        m_ViewportHovered = overWork && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
        m_ViewportFocused = m_ViewportHovered;

        DrawFileDialogs();
        DrawConfirmDialog();
    }

    void DrawFileDialogs()
    {
        if (m_ShowOpenDialog)
        {
            ImGui::OpenPopup("Open Stage");
            m_ShowOpenDialog = false;
        }
        if (m_ShowSaveDialog)
        {
            ImGui::OpenPopup("Save Stage As");
            m_ShowSaveDialog = false;
            snprintf(m_SaveName, sizeof(m_SaveName), "%s", m_StageFile.filename().generic_string().c_str());
        }

        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Open Stage", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextDisabled("%s", m_BrowseDir.generic_string().c_str());
            ImGui::Separator();
            ImGui::BeginChild("BrowseList", ImVec2(420, 260), true);
            if (m_BrowseDir.has_parent_path())
            {
                if (ImGui::Selectable(".."))
                    m_BrowseDir = m_BrowseDir.parent_path();
            }
            std::error_code ec;
            std::vector<std::filesystem::path> dirs, files;
            for (const auto& entry : std::filesystem::directory_iterator(m_BrowseDir, ec))
            {
                if (entry.is_directory())
                    dirs.push_back(entry.path());
                else if (entry.path().extension() == ".stage")
                    files.push_back(entry.path());
            }
            std::sort(dirs.begin(), dirs.end());
            std::sort(files.begin(), files.end());
            for (const auto& d : dirs)
                if (ImGui::Selectable(("[dir] " + d.filename().generic_string()).c_str()))
                    m_BrowseDir = d;
            for (const auto& f : files)
            {
                const bool sel = (m_BrowseSelection == f);
                if (ImGui::Selectable(f.filename().generic_string().c_str(), sel))
                    m_BrowseSelection = f;
            }
            ImGui::EndChild();
            if (ImGui::Button("Load", ImVec2(120, 0)) && !m_BrowseSelection.empty())
            {
                RequestConfirm("load", m_BrowseSelection);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120, 0)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Save Stage As", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::InputText("File name", m_SaveName, sizeof(m_SaveName));
            if (ImGui::Button("Save", ImVec2(120, 0)))
            {
                std::filesystem::path target = m_BrowseDir / m_SaveName;
                if (target.extension() != ".stage")
                    target += ".stage";
                SaveStage(target);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120, 0)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    void ApplyVisibility(ecs::Prim prim, bool hidden)
    {
        if (!m_RtReady)
            return;
        if (prim.HasAttribute<ecs::ModelAttribute>())
        {
            if (prim.HasAttribute<ecs::NameAttribute>())
                m_Rt.SetModelVisible(prim.GetAttribute<ecs::NameAttribute>().value, !hidden);
        }
        else if (prim.HasAttribute<ecs::DirectionalLightAttribute>())
            m_Rt.SetSunEnabled(!hidden);
        else if (prim.HasAttribute<ecs::SkyAttribute>())
            m_Rt.SetSkyEnabled(!hidden);
        else if (prim.HasAttribute<ecs::NameAttribute>() && m_AddedObjects.count(prim.GetEntity()))
            m_Rt.SetObjectVisible(prim.GetAttribute<ecs::NameAttribute>().value, !hidden);
    }

    static float DistancePointSegment(const ImVec2& p, const ImVec2& a, const ImVec2& b)
    {
        const float abx = b.x - a.x;
        const float aby = b.y - a.y;
        const float lengthSquared = abx * abx + aby * aby;
        float t = 0.f;
        if (lengthSquared > 1e-6f)
            t = std::clamp(((p.x - a.x) * abx + (p.y - a.y) * aby) / lengthSquared, 0.f, 1.f);
        const float cx = a.x + abx * t;
        const float cy = a.y + aby * t;
        const float dx = p.x - cx;
        const float dy = p.y - cy;
        return std::sqrt(dx * dx + dy * dy);
    }

    static ImU32 AxisColor(int axis, bool highlighted)
    {
        if (highlighted)
            return ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.85f, 0.2f, 1.0f));
        if (axis == 0)
            return ImGui::ColorConvertFloat4ToU32(ImVec4(0.90f, 0.25f, 0.25f, 1.0f));
        if (axis == 1)
            return ImGui::ColorConvertFloat4ToU32(ImVec4(0.30f, 0.85f, 0.30f, 1.0f));
        return ImGui::ColorConvertFloat4ToU32(ImVec4(0.30f, 0.45f, 0.95f, 1.0f));
    }

    static dm::quaternion<float> MultiplyQuat(const dm::quaternion<float>& a, const dm::quaternion<float>& b)
    {
        return dm::quaternion<float>(
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w);
    }

    static dm::float3 RotateVec(const dm::quaternion<float>& q, const dm::float3& v)
    {
        const dm::quaternion<float> p = dm::quaternion<float>(0.f, v.x, v.y, v.z);
        const dm::quaternion<float> r = q * p * dm::conjugate(q);
        return dm::float3(r.x, r.y, r.z);
    }

    static dm::float3 QuatToEulerDeg(const dm::float4& q)
    {
        const float x = q.x, y = q.y, z = q.z, w = q.w;
        const float sinp = 2.f * (w * y - z * x);
        const float pitch = std::abs(sinp) >= 1.f ? std::copysign(dm::PI_f * 0.5f, sinp) : std::asin(sinp);
        const float roll = std::atan2(2.f * (w * x + y * z), 1.f - 2.f * (x * x + y * y));
        const float yaw = std::atan2(2.f * (w * z + x * y), 1.f - 2.f * (y * y + z * z));
        return dm::float3(roll, pitch, yaw) * (180.f / dm::PI_f);
    }

    static dm::float4 EulerDegToQuat(const dm::float3& e)
    {
        const float r = e.x * dm::PI_f / 180.f, p = e.y * dm::PI_f / 180.f, y = e.z * dm::PI_f / 180.f;
        const float cr = std::cos(r * 0.5f), sr = std::sin(r * 0.5f);
        const float cp = std::cos(p * 0.5f), sp = std::sin(p * 0.5f);
        const float cy = std::cos(y * 0.5f), sy = std::sin(y * 0.5f);
        return dm::float4(
            sr * cp * cy - cr * sp * sy,
            cr * sp * cy + sr * cp * sy,
            cr * cp * sy - sr * sp * cy,
            cr * cp * cy + sr * sp * sy);
    }

    bool ProjectToScreen(const dm::float3& world, ImVec2& out) const
    {
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float aspect = display.x / std::max(display.y, 1.f);
        const dm::float4x4 proj = dm::perspProjD3DStyleReverse(m_Rt.GetFovRadians(), aspect, 0.1f);
        const dm::float4x4 viewProj = dm::affineToHomogeneous(m_Rt.GetCameraWorldToView()) * proj;
        dm::float4 clip = dm::float4(world, 1.f) * viewProj;
        if (clip.w <= 1e-4f)
            return false;
        const dm::float3 ndc = dm::float3(clip.x, clip.y, clip.z) / clip.w;
        out = ImVec2((ndc.x * 0.5f + 0.5f) * display.x, (1.f - (ndc.y * 0.5f + 0.5f)) * display.y);
        return out.x >= m_ViewportPos.x && out.y >= m_ViewportPos.y &&
            out.x <= m_ViewportPos.x + m_ViewportSize.x && out.y <= m_ViewportPos.y + m_ViewportSize.y;
    }

    void DrawEditorGizmo()
    {
        if (m_Selected == entt::null)
        {
            m_GizmoHover = 0;
            return;
        }
        ecs::Prim prim(m_Stage.GetRegistry(), m_Selected);
        if (!prim.IsValid() || !prim.HasAttribute<ecs::TransformAttribute>())
        {
            m_GizmoHover = 0;
            return;
        }
        ecs::TransformAttribute& transform = prim.GetAttribute<ecs::TransformAttribute>();
        const bool isLight = prim.HasAttribute<ecs::DirectionalLightAttribute>();
        const dm::float3 gizmoCenter = isLight ? m_Rt.GetSceneCenter() : transform.translation;
        ImVec2 origin;
        if (!ProjectToScreen(gizmoCenter, origin))
        {
            m_GizmoHover = 0;
            return;
        }
        const float distanceToCamera = dm::length(gizmoCenter - m_Rt.GetCameraPosition());
        const float worldSize = std::max(0.25f, distanceToCamera * 0.12f);
        dm::float3 axes[3] = { dm::float3(1.f, 0.f, 0.f), dm::float3(0.f, 1.f, 0.f), dm::float3(0.f, 0.f, 1.f) };
        if (m_GizmoLocal)
        {
            const dm::quaternion<float> q = dm::quaternion<float>::fromXYZW(transform.rotation);
            for (int i = 0; i < 3; i++)
                axes[i] = RotateVec(q, axes[i]);
        }
        ImVec2 ends[3];
        bool endValid[3] = { false, false, false };
        for (int i = 0; i < 3; i++)
        {
            ImVec2 projected;
            if (ProjectToScreen(gizmoCenter + axes[i] * worldSize, projected))
            {
                ends[i] = projected;
                endValid[i] = true;
            }
        }
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        drawList->PushClipRect(m_ViewportPos, ImVec2(m_ViewportPos.x + m_ViewportSize.x, m_ViewportPos.y + m_ViewportSize.y), true);
        int hover = 0;
        if (!isLight)
        {
            for (int i = 0; i < 3; i++)
            {
                if (!endValid[i])
                    continue;
                const float sx = origin.x + (ends[i].x - origin.x) * 1.15f;
                const float sy = origin.y + (ends[i].y - origin.y) * 1.15f;
                const float dx = mouse.x - sx;
                const float dy = mouse.y - sy;
                if (dx * dx + dy * dy < 100.f)
                    hover = 7 + i;
            }
            if (hover == 0)
            {
                for (int i = 0; i < 3; i++)
                {
                    if (endValid[i] && DistancePointSegment(mouse, origin, ends[i]) < 7.f)
                        hover = 1 + i;
                }
            }
        }
        if (hover == 0)
        {
            for (int i = 0; i < 3; i++)
            {
                const dm::float3 u = axes[(i + 1) % 3];
                const dm::float3 v = axes[(i + 2) % 3];
                ImVec2 previous;
                bool hasPrevious = false;
                float best = 1e9f;
                const int segments = 48;
                for (int k = 0; k <= segments; k++)
                {
                    const float angle = (float(k) / float(segments)) * 2.f * dm::PI_f;
                    ImVec2 projected;
                    if (!ProjectToScreen(gizmoCenter + (u * std::cos(angle) + v * std::sin(angle)) * (worldSize * 0.78f), projected))
                    {
                        hasPrevious = false;
                        continue;
                    }
                    if (hasPrevious)
                        best = std::min(best, DistancePointSegment(mouse, previous, projected));
                    previous = projected;
                    hasPrevious = true;
                }
                if (best < 7.f)
                {
                    hover = 4 + i;
                    break;
                }
            }
        }
        m_GizmoHover = hover;
        for (int i = 0; i < 3; i++)
        {
            const dm::float3 u = axes[(i + 1) % 3];
            const dm::float3 v = axes[(i + 2) % 3];
            const bool highlighted = (m_GizmoHover == 4 + i || m_GizmoActive == 4 + i);
            ImVec2 previous;
            bool hasPrevious = false;
            const int segments = 48;
            for (int k = 0; k <= segments; k++)
            {
                const float angle = (float(k) / float(segments)) * 2.f * dm::PI_f;
                ImVec2 projected;
                if (!ProjectToScreen(gizmoCenter + (u * std::cos(angle) + v * std::sin(angle)) * (worldSize * 0.78f), projected))
                {
                    hasPrevious = false;
                    continue;
                }
                if (hasPrevious)
                    drawList->AddLine(previous, projected, AxisColor(i, highlighted), highlighted ? 2.5f : 1.5f);
                previous = projected;
                hasPrevious = true;
            }
        }
        if (!isLight)
        {
            for (int i = 0; i < 3; i++)
            {
                if (!endValid[i])
                    continue;
                const bool translateHighlighted = (m_GizmoHover == 1 + i || m_GizmoActive == 1 + i);
                const bool scaleHighlighted = (m_GizmoHover == 7 + i || m_GizmoActive == 7 + i);
                const float dirX = ends[i].x - origin.x;
                const float dirY = ends[i].y - origin.y;
                const float dirLength = std::sqrt(dirX * dirX + dirY * dirY);
                {
                    drawList->AddLine(origin, ends[i], AxisColor(i, translateHighlighted), translateHighlighted ? 3.f : 2.f);
                    if (dirLength > 1.f)
                    {
                        const float dx = dirX / dirLength;
                        const float dy = dirY / dirLength;
                        const ImVec2 base(ends[i].x - dx * 12.f, ends[i].y - dy * 12.f);
                        drawList->AddTriangleFilled(
                            ends[i],
                            ImVec2(base.x - dy * 6.f, base.y + dx * 6.f),
                            ImVec2(base.x + dy * 6.f, base.y - dx * 6.f),
                            AxisColor(i, translateHighlighted));
                    }
                }
                {
                    const float sx = origin.x + dirX * 1.15f;
                    const float sy = origin.y + dirY * 1.15f;
                    drawList->AddRectFilled(ImVec2(sx - 5.f, sy - 5.f), ImVec2(sx + 5.f, sy + 5.f), AxisColor(i, scaleHighlighted));
                }
            }
        }
        if (hover != 0 && m_GizmoActive == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_GizmoActive = hover;
            m_DragStartMouse = mouse;
            m_DragStartTransform = transform;
            m_DragEntity = m_Selected;
            if (prim.HasAttribute<ecs::CameraAttribute>())
                m_DragStartCamTarget = prim.GetAttribute<ecs::CameraAttribute>().target;
        }
        if (m_GizmoActive != 0 && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            ecs::Prim dragPrim(m_Stage.GetRegistry(), m_DragEntity);
            if (dragPrim.IsValid() && dragPrim.HasAttribute<ecs::TransformAttribute>())
            {
                const auto& current = dragPrim.GetAttribute<ecs::TransformAttribute>();
                m_UndoStack.push_back({ m_DragEntity, m_DragStartTransform, current });
                m_RedoStack.clear();
                m_Dirty = true;
            }
            m_GizmoActive = 0;
        }
        if (m_GizmoActive == 0)
        {
            drawList->PopClipRect();
            return;
        }
        const int mode = (m_GizmoActive - 1) / 3;
        const int axisIndex = (m_GizmoActive - 1) % 3;
        const float deltaX = mouse.x - m_DragStartMouse.x;
        const float deltaY = mouse.y - m_DragStartMouse.y;
        if (mode == 1)
        {
            const dm::float3 axis = axes[axisIndex];
            dm::float3 u = dm::cross(axis, dm::float3(0.f, 1.f, 0.f));
            if (dm::length(u) < 1e-4f)
                u = dm::cross(axis, dm::float3(1.f, 0.f, 0.f));
            u = dm::normalize(u);
            const dm::float3 v = dm::cross(axis, u);
            const ImVec2 disp = ImGui::GetIO().DisplaySize;
            const dm::float4x4 pr = perspProjD3DStyleReverse(m_Rt.GetFovRadians(), disp.x / std::max(disp.y, 1.f), 0.1f);
            const dm::float4x4 inv = inverse(affineToHomogeneous(m_Rt.GetCameraWorldToView()) * pr);
            auto rayAngle = [&](const ImVec2& mp) -> float
            {
                const float nx = (mp.x / disp.x) * 2.f - 1.f;
                const float ny = 1.f - (mp.y / disp.y) * 2.f;
                const dm::float4 nH = inv * dm::float4(nx, ny, 1.f, 1.f);
                const dm::float4 fH = inv * dm::float4(nx, ny, 0.f, 1.f);
                const dm::float3 o = dm::float3(nH.x / nH.w, nH.y / nH.w, nH.z / nH.w);
                const dm::float3 f = dm::float3(fH.x / fH.w, fH.y / fH.w, fH.z / fH.w);
                const dm::float3 d = dm::normalize(f - o);
                const float denom = dm::dot(d, axis);
                if (std::abs(denom) < 1e-5f)
                    return 0.f;
                const float t = dm::dot(gizmoCenter - o, axis) / denom;
                const dm::float3 p = o + d * t - gizmoCenter;
                return std::atan2(dm::dot(p, v), dm::dot(p, u));
            };
            float angleDelta = rayAngle(mouse) - rayAngle(m_DragStartMouse);
            while (angleDelta > dm::PI_f)
                angleDelta -= 2.f * dm::PI_f;
            while (angleDelta < -dm::PI_f)
                angleDelta += 2.f * dm::PI_f;
            const dm::quaternion<float> startRotation = dm::quaternion<float>::fromXYZW(m_DragStartTransform.rotation);
            const dm::quaternion<float> deltaRotation = dm::rotationQuat(axis, angleDelta);
            const dm::quaternion<float> result = dm::normalize(MultiplyQuat(deltaRotation, startRotation));
            transform.rotation = dm::float4(result.x, result.y, result.z, result.w);
            drawList->PopClipRect();
            return;
        }
        if (!endValid[axisIndex])
            return;
        const float dirX = ends[axisIndex].x - origin.x;
        const float dirY = ends[axisIndex].y - origin.y;
        const float dirLength = std::sqrt(dirX * dirX + dirY * dirY);
        if (dirLength <= 1.f)
            return;
        const float projectedDelta = (deltaX * dirX + deltaY * dirY) / dirLength;
        if (mode == 0)
        {
            const float worldPerPixel = worldSize / dirLength;
            transform.translation[axisIndex] = m_DragStartTransform.translation[axisIndex] + projectedDelta * worldPerPixel;
        }
        else
        {
            const float factor = std::max(0.05f, 1.f + projectedDelta / dirLength);
            transform.scaling[axisIndex] = std::max(0.01f, m_DragStartTransform.scaling[axisIndex] * factor);
        }
        if (prim.HasAttribute<ecs::CameraAttribute>())
        {
            auto& cam = prim.GetAttribute<ecs::CameraAttribute>();
            const dm::float3 delta = transform.translation - m_DragStartTransform.translation;
            cam.position = transform.translation;
            cam.target = m_DragStartCamTarget + delta;
        }
        drawList->PopClipRect();
    }

    void DrawViewportIcons()
    {
        ImFont* font = ImGui::GetFont();
        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        drawList->PushClipRect(m_ViewportPos, ImVec2(m_ViewportPos.x + m_ViewportSize.x, m_ViewportPos.y + m_ViewportSize.y), true);
        const ImU32 iconColor = IM_COL32(80, 220, 120, 255);
        const float iconSize = 30.f;
        const dm::float3 sceneCenter = m_Rt.GetSceneCenter();
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            const char* icon = nullptr;
            dm::float3 worldPos(0.f);
            if (prim.HasAttribute<ecs::CameraAttribute>())
            {
                worldPos = prim.GetAttribute<ecs::CameraAttribute>().position;
                icon = ICON_FA_CAMERA;
            }
            else if (prim.HasAttribute<ecs::DirectionalLightAttribute>())
            {
                worldPos = sceneCenter;
                icon = ICON_FA_SUN;
            }
            else if (prim.HasAttribute<ecs::SkyAttribute>())
            {
                worldPos = sceneCenter;
                icon = ICON_FA_CLOUD;
            }
            if (!icon)
                continue;
            ImVec2 screen;
            if (ProjectToScreen(worldPos, screen))
            {
                if (icon == ICON_FA_CLOUD)
                    screen.x += 40.f;
                drawList->AddText(font, iconSize, ImVec2(screen.x - iconSize * 0.5f, screen.y - iconSize * 0.5f), iconColor, icon);
            }
        }
        drawList->PopClipRect();
    }

    void DrawViewportOverlays()
    {
        ImDrawList* drawList = ImGui::GetForegroundDrawList();
        drawList->PushClipRect(m_ViewportPos, ImVec2(m_ViewportPos.x + m_ViewportSize.x, m_ViewportPos.y + m_ViewportSize.y), true);
        const ImU32 selGreen = IM_COL32(60, 255, 120, 255);
        if (m_Selected != entt::null)
        {
            ecs::Prim prim(m_Stage.GetRegistry(), m_Selected);
            if (prim.IsValid())
            {
                dm::float3 t, s; dm::quaternion<float> r; dm::float4 c;
                GetProxy(prim, t, r, s, c);
                ImVec2 pts[8];
                bool ok[8];
                for (int i = 0; i < 8; i++)
                {
                    const dm::float3 local((i & 1) ? s.x : -s.x, (i & 2) ? s.y : -s.y, (i & 4) ? s.z : -s.z);
                    ok[i] = ProjectToScreen(t + RotateVec(r, local), pts[i]);
                }
                const int edges[12][2] = { {0,1},{1,3},{3,2},{2,0},{4,5},{5,7},{7,6},{6,4},{0,4},{1,5},{2,6},{3,7} };
                for (auto& e : edges)
                    if (ok[e[0]] && ok[e[1]])
                        drawList->AddLine(pts[e[0]], pts[e[1]], selGreen, 2.f);
            }
        }
        if (m_GizmoActive != 0 && m_DragEntity != entt::null)
        {
            ecs::Prim dp(m_Stage.GetRegistry(), m_DragEntity);
            if (dp.IsValid() && dp.HasAttribute<ecs::TransformAttribute>())
            {
                const auto& cur = dp.GetAttribute<ecs::TransformAttribute>();
                char buf[160];
                const int mode = (m_GizmoActive - 1) / 3;
                if (mode == 0)
                {
                    const dm::float3 d = cur.translation - m_DragStartTransform.translation;
                    snprintf(buf, sizeof(buf), "Move  (%.2f, %.2f, %.2f)  |d|=%.2f", d.x, d.y, d.z, dm::length(d));
                }
                else if (mode == 1)
                {
                    const dm::quaternion<float> q0 = dm::quaternion<float>::fromXYZW(m_DragStartTransform.rotation);
                    const dm::quaternion<float> q1 = dm::quaternion<float>::fromXYZW(cur.rotation);
                    const float dot = std::abs(dm::dot(q0, q1));
                    const float deg = 2.f * std::acos(std::min(1.f, dot)) * 180.f / dm::PI_f;
                    snprintf(buf, sizeof(buf), "Rotate  %.1f deg", deg);
                }
                else
                {
                    snprintf(buf, sizeof(buf), "Scale  (%.2f, %.2f, %.2f)", cur.scaling.x, cur.scaling.y, cur.scaling.z);
                }
                const ImVec2 mp = ImGui::GetIO().MousePos;
                const ImVec2 ts = ImGui::CalcTextSize(buf);
                drawList->AddRectFilled(ImVec2(mp.x + 14.f, mp.y - 26.f), ImVec2(mp.x + 22.f + ts.x, mp.y - 6.f), IM_COL32(10, 12, 14, 220), 3.f);
                drawList->AddText(ImVec2(mp.x + 18.f, mp.y - 22.f), selGreen, buf);
            }
        }
        drawList->PopClipRect();
    }

    void DrawStagePanel()
    {
        ImGui::Begin("Stage");
        if (ImGui::Button("Add"))
        {
            ecs::Prim prim = m_Stage.CreatePrim();
            ecs::AttributeRegistry::Get().AddDefault(m_Stage.GetRegistry(), prim.GetEntity(), "Name");
            ecs::AttributeRegistry::Get().AddDefault(m_Stage.GetRegistry(), prim.GetEntity(), "Transform");
            m_Selected = prim.GetEntity();
            Log("Added prim");
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove") && m_Selected != entt::null)
        {
            RequestConfirm("remove", {});
        }
        ImGui::SameLine();
        if (ImGui::Button("Refresh"))
            RefreshContent();
        ImGui::Separator();
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            std::string label = prim.HasAttribute<ecs::NameAttribute>()
                ? prim.GetAttribute<ecs::NameAttribute>().value
                : ("Prim " + std::to_string(uint32_t(prim.GetEntity())));
            const bool hidden = m_Hidden.count(prim.GetEntity()) > 0;

            ImGui::PushID(int(uint32_t(prim.GetEntity())));
            const ImVec2 eyePos = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("##eye", ImVec2(18, 18));
            if (ImGui::IsItemClicked())
            {
                const bool newHidden = !hidden;
                if (newHidden) m_Hidden.insert(prim.GetEntity());
                else m_Hidden.erase(prim.GetEntity());
                ApplyVisibility(prim, newHidden);
                Log((newHidden ? "Hidden " : "Shown ") + label);
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImU32 eyeCol = ImGui::GetColorU32(hidden ? ImGuiCol_TextDisabled : ImGuiCol_CheckMark);
            dl->AddText(ImGui::GetFont(), 14.f, eyePos, eyeCol, hidden ? ICON_FA_EYE_SLASH : ICON_FA_EYE);
            ImGui::SameLine();
            std::string displayLabel = label;
            if (prim.HasAttribute<ecs::CameraAttribute>())
                displayLabel = std::string(ICON_FA_CAMERA) + " " + label;
            else if (prim.HasAttribute<ecs::DirectionalLightAttribute>())
                displayLabel = std::string(ICON_FA_SUN) + " " + label;
            if (hidden)
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(displayLabel.c_str(), m_Selected == prim.GetEntity()))
            {
                m_Selected = prim.GetEntity();
                Log("Selected " + label);
            }
            if (hidden)
                ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::End();
    }

    struct TransformChange { entt::entity entity; ecs::TransformAttribute before; ecs::TransformAttribute after; };

    void ApplyTransformChange(const TransformChange& c, bool useAfter)
    {
        ecs::Prim prim(m_Stage.GetRegistry(), c.entity);
        if (!prim.IsValid() || !prim.HasAttribute<ecs::TransformAttribute>())
            return;
        prim.GetAttribute<ecs::TransformAttribute>() = useAfter ? c.after : c.before;
        SyncAddedObjects();
        auto objIt = m_AddedObjects.find(c.entity);
        if (objIt != m_AddedObjects.end())
        {
            const auto& t = prim.GetAttribute<ecs::TransformAttribute>();
            m_Rt.SetPhysicsBodyTransform(objIt->second, t.translation, t.rotation);
        }
    }

    void Undo()
    {
        if (m_UndoStack.empty())
            return;
        TransformChange c = m_UndoStack.back();
        m_UndoStack.pop_back();
        ApplyTransformChange(c, false);
        m_RedoStack.push_back(c);
        Log("Undo");
    }

    void Redo()
    {
        if (m_RedoStack.empty())
            return;
        TransformChange c = m_RedoStack.back();
        m_RedoStack.pop_back();
        ApplyTransformChange(c, true);
        m_UndoStack.push_back(c);
        Log("Redo");
    }

    void DrawAttributePanel()
    {
        ImGui::Begin("Attribute");
        ecs::Prim prim;
        if (m_Selected != entt::null)
            prim = ecs::Prim(m_Stage.GetRegistry(), m_Selected);
        if (!prim.IsValid())
        {
            ImGui::TextDisabled("Select a prim in Stage or click it in the Viewport.");
            ImGui::End();
            return;
        }

        if (ImGui::Button("+ Add Attribute"))
            ImGui::OpenPopup("AddAttributePopup");
        if (ImGui::BeginPopup("AddAttributePopup"))
        {
            bool any = false;
            for (const std::string& name : ecs::AttributeRegistry::Get().GetAttributeNames())
            {
                if (ecs::AttributeRegistry::Get().Has(m_Stage.GetRegistry(), prim.GetEntity(), name))
                    continue;
                any = true;
                if (ImGui::MenuItem(name.c_str()))
                {
                    ecs::AttributeRegistry::Get().AddDefault(m_Stage.GetRegistry(), prim.GetEntity(), name);
                    Log("Added attribute " + name);
                    if (name == "Jolt Physics")
                        ApplyPhysicsAttribute(prim);
                }
            }
            if (!any)
                ImGui::TextDisabled("All attributes present");
            ImGui::EndPopup();
        }
        ImGui::Separator();

        for (const std::string& name : ecs::AttributeRegistry::Get().GetAttributeNames())
        {
            if (!ecs::AttributeRegistry::Get().Has(m_Stage.GetRegistry(), prim.GetEntity(), name))
                continue;
            ImGui::PushID(name.c_str());
            if (ImGui::CollapsingHeader(name.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
            {
                DrawAttribute(prim, name);
                if (ImGui::SmallButton("Remove"))
                {
                    if (name == "Jolt Physics")
                        RemovePhysicsForObject(prim);
                    ecs::AttributeRegistry::Get().Remove(m_Stage.GetRegistry(), prim.GetEntity(), name);
                    Log("Removed attribute " + name);
                }
            }
            ImGui::PopID();
        }
        ImGui::End();
    }

    void DrawAttribute(ecs::Prim prim, const std::string& name)
    {
        if (name == "Name")
        {
            auto& a = prim.GetAttribute<ecs::NameAttribute>();
            char buffer[256];
            snprintf(buffer, sizeof(buffer), "%s", a.value.c_str());
            if (ImGui::InputText("Value", buffer, sizeof(buffer)))
                a.value = buffer;
        }
        else if (name == "Tag")
        {
            auto& a = prim.GetAttribute<ecs::TagAttribute>();
            char buffer[256];
            snprintf(buffer, sizeof(buffer), "%s", a.value.c_str());
            if (ImGui::InputText("Value", buffer, sizeof(buffer)))
                a.value = buffer;
        }
        else if (name == "Transform")
        {
            auto& a = prim.GetAttribute<ecs::TransformAttribute>();
            const ecs::TransformAttribute before = a;
            bool edited = false;
            ImGui::DragFloat3("Translation", &a.translation.x, 0.05f);
            edited |= ImGui::IsItemDeactivatedAfterEdit();
            dm::float3 euler = QuatToEulerDeg(a.rotation);
            if (ImGui::DragFloat3("Rotation (deg)", &euler.x, 1.f))
            {
                a.rotation = EulerDegToQuat(euler);
                edited = true;
            }
            edited |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::DragFloat3("Scaling", &a.scaling.x, 0.05f);
            edited |= ImGui::IsItemDeactivatedAfterEdit();
            if (edited)
            {
                m_UndoStack.push_back({ prim.GetEntity(), before, a });
                m_RedoStack.clear();
                m_Dirty = true;
            }
        }
        else if (name == "Camera")
        {
            auto& a = prim.GetAttribute<ecs::CameraAttribute>();
            ImGui::DragFloat3("Position", &a.position.x, 0.05f);
            ImGui::DragFloat3("Target", &a.target.x, 0.05f);
            ImGui::DragFloat3("Up", &a.up.x, 0.01f);
            ImGui::DragFloat("FOV", &a.fovDegrees, 0.5f, 1.f, 179.f);
            ImGui::DragFloat("Near", &a.zNear, 0.001f, 0.001f, 10.f);
            ImGui::DragFloat("Far", &a.zFar, 1.f, 1.f, 100000.f);
        }
        else if (name == "DirectionalLight")
        {
            auto& a = prim.GetAttribute<ecs::DirectionalLightAttribute>();
            ImGui::DragFloat3("Direction", &a.direction.x, 0.01f);
            ImGui::DragFloat3("Color", &a.color.x, 0.01f);
            ImGui::DragFloat("Irradiance", &a.irradiance, 0.05f, 0.f, 100.f);
            ImGui::DragFloat("Angular Size", &a.angularSize, 0.01f, 0.1f, 90.f);
        }
        else if (name == "Sky")
        {
            auto& a = prim.GetAttribute<ecs::SkyAttribute>();
            ImGui::DragFloat3("Sky Color", &a.skyColor.x, 0.01f);
            ImGui::DragFloat3("Horizon Color", &a.horizonColor.x, 0.01f);
            ImGui::DragFloat3("Ground Color", &a.groundColor.x, 0.01f);
            ImGui::DragFloat("Brightness", &a.brightness, 0.005f, 0.f, 10.f);
        }
        else if (name == "Model")
        {
            auto& a = prim.GetAttribute<ecs::ModelAttribute>();
            char buffer[512];
            snprintf(buffer, sizeof(buffer), "%s", a.path.c_str());
            if (ImGui::InputText("Path", buffer, sizeof(buffer)))
                a.path = buffer;
            const std::string modelName = prim.HasAttribute<ecs::NameAttribute>() ? prim.GetAttribute<ecs::NameAttribute>().value : std::string();
            const auto mats = m_Rt.GetModelMaterials(modelName);
            if (!mats.empty())
            {
                char hdr[64];
                snprintf(hdr, sizeof(hdr), "Materials (%zu)", mats.size());
                if (ImGui::CollapsingHeader(hdr))
                {
                    for (const auto& m : mats)
                    {
                        ImGui::PushID(m.name.c_str());
                        if (m.baseTexture)
                            ImGui::Image((ImTextureID)(uintptr_t)m.baseTexture.Get(), ImVec2(44, 44));
                        else
                            ImGui::ColorButton("##base", ImVec4(m.baseColor.x, m.baseColor.y, m.baseColor.z, 1.f),
                                ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(44, 44));
                        ImGui::SameLine();
                        ImGui::BeginGroup();
                        ImGui::Text("%s", m.name.empty() ? "(unnamed)" : m.name.c_str());
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Edit"))
                            EditMaterial(modelName, m.name);
                        ImGui::TextDisabled("rough %.2f  metal %.2f", m.roughness, m.metalness);
                        if (!m.slots.empty())
                        {
                            std::string joined;
                            for (const auto& s : m.slots)
                            {
                                if (!joined.empty()) joined += " + ";
                                joined += s;
                            }
                            ImGui::TextDisabled("%s", joined.c_str());
                        }
                        ImGui::EndGroup();
                        ImGui::Separator();
                        ImGui::PopID();
                    }
                }
            }
        }
        else if (name == "Jolt Physics")
        {
            auto& a = prim.GetAttribute<ecs::JoltPhysicsAttribute>();
            if (ImGui::Checkbox("Static", &a.isStatic))
                ApplyPhysicsAttribute(prim);
            if (ImGui::SliderFloat("Friction", &a.friction, 0.f, 1.f))
                ApplyPhysicsAttribute(prim);
            if (ImGui::SliderFloat("Restitution", &a.restitution, 0.f, 1.f))
                ApplyPhysicsAttribute(prim);
        }
        else if (name == "Script")
        {
            auto& a = prim.GetAttribute<ecs::ScriptAttribute>();
            char buffer[512];
            snprintf(buffer, sizeof(buffer), "%s", a.path.c_str());
            if (ImGui::InputText("Path (.lua)", buffer, sizeof(buffer)))
            {
                a.path = buffer;
                m_Dirty = true;
            }
            ImGui::TextDisabled("Runs update(dt) during Play. API: engine.log/get_position/set_position/spawn/time");
        }
        else if (name == "Primitive")
        {
            const auto& a = prim.GetAttribute<ecs::PrimitiveAttribute>();
            const char* types[] = { "Cube", "Sphere", "Plane", "Cylinder", "Cone" };
            const int t = (a.type >= 0 && a.type < 5) ? a.type : 0;
            ImGui::Text("Type: %s", types[t]);
        }
    }

    void DrawContentPanel()
    {
        ImGui::Begin("Content");
        ImGui::PushItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Filter...", m_ContentFilter, sizeof(m_ContentFilter));
        ImGui::PopItemWidth();
        const std::string filter = m_ContentFilter;
        auto matches = [&](const std::filesystem::path& p)
        {
            return filter.empty() || p.filename().generic_string().find(filter) != std::string::npos;
        };
        auto clicked = [&]()
        {
            return ImGui::IsItemClicked() || (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left));
        };
        if (ImGui::CollapsingHeader("Archetypes", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (m_Archtypes.empty())
                ImGui::TextDisabled("No archetypes found.");
            for (const auto& path : m_Archtypes)
            {
                if (!matches(path))
                    continue;
                if (ImGui::Selectable(path.filename().generic_string().c_str()) && clicked())
                {
                    ecs::Archtype archtype;
                    if (archtype.Load(path))
                    {
                        ecs::Prim prim = m_Stage.Instantiate(archtype);
                        m_Selected = prim.GetEntity();
                        Log("Instanced archetype " + path.filename().generic_string());
                    }
                    else
                    {
                        Log("Failed to load archetype " + path.generic_string());
                    }
                }
            }
        }
        if (ImGui::CollapsingHeader("Models", ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (m_Models.empty())
                ImGui::TextDisabled("No models found.");
            for (const auto& path : m_Models)
            {
                if (!matches(path))
                    continue;
                if (ImGui::Selectable(path.filename().generic_string().c_str()))
                {
                    ecs::Prim prim;
                    if (m_Selected != entt::null)
                        prim = ecs::Prim(m_Stage.GetRegistry(), m_Selected);
                    if (prim.IsValid())
                    {
                        if (!prim.HasAttribute<ecs::ModelAttribute>())
                            ecs::AttributeRegistry::Get().AddDefault(m_Stage.GetRegistry(), prim.GetEntity(), "Model");
                        prim.GetAttribute<ecs::ModelAttribute>().path = std::filesystem::relative(path, m_ProjectRoot.empty() ? m_RootDir : m_ProjectRoot).generic_string();
                        Log("Assigned model to selected prim");
                    }
                    else
                    {
                        Log("Select a prim to assign a model");
                    }
                }
            }
        }
        ImGui::End();
    }

    std::vector<std::string> CommandSuggestions(const std::string& prefix)
    {
        std::vector<std::string> base = { "help", "clear", "list", "load ", "save", "play", "frame", "select ", "hide ", "show " };
        std::vector<std::string> out;
        for (const auto& b : base)
            if (b.rfind(prefix, 0) == 0)
                out.push_back(b);
        const std::string sp = prefix;
        for (const char* verb : { "select ", "hide ", "show " })
        {
            const std::string v = verb;
            if (sp.rfind(v, 0) == 0)
            {
                const std::string arg = sp.substr(v.size());
                for (ecs::Prim prim : m_Stage.GetPrims())
                {
                    std::string name = prim.HasAttribute<ecs::NameAttribute>()
                        ? prim.GetAttribute<ecs::NameAttribute>().value
                        : ("Prim " + std::to_string(uint32_t(prim.GetEntity())));
                    if (name.rfind(arg, 0) == 0)
                        out.push_back(v + name);
                }
            }
        }
        return out;
    }

    void ExecuteCommand(const std::string& line)
    {
        Log("> " + line);
        const size_t sp = line.find(' ');
        const std::string cmd = line.substr(0, sp);
        const std::string arg = sp == std::string::npos ? "" : line.substr(sp + 1);

        if (cmd == "help")
        {
            Log("commands: help, clear, list, load <path>, save, play, frame, select <name>, hide <name>, show <name>");
        }
        else if (cmd == "clear")
        {
            m_Log.clear();
        }
        else if (cmd == "list")
        {
            for (ecs::Prim prim : m_Stage.GetPrims())
                Log(prim.HasAttribute<ecs::NameAttribute>() ? prim.GetAttribute<ecs::NameAttribute>().value : "unnamed");
        }
        else if (cmd == "load")
        {
            if (!arg.empty()) RestartWithStage(arg);
        }
        else if (cmd == "save")
        {
            SaveStage(m_StageFile);
        }
        else if (cmd == "play")
        {
            Play();
        }
        else if (cmd == "frame")
        {
            m_Rt.FrameCamera();
            if (!m_RtEnabled)
                m_Camera.LookAt(m_Rt.GetCameraPosition(), m_Rt.GetCameraTarget());
        }
        else if (cmd == "select" || cmd == "hide" || cmd == "show")
        {
            for (ecs::Prim prim : m_Stage.GetPrims())
            {
                const std::string name = prim.HasAttribute<ecs::NameAttribute>()
                    ? prim.GetAttribute<ecs::NameAttribute>().value
                    : ("Prim " + std::to_string(uint32_t(prim.GetEntity())));
                if (name == arg)
                {
                    if (cmd == "select") { m_Selected = prim.GetEntity(); Log("Selected " + name); }
                    else if (cmd == "hide") { m_Hidden.insert(prim.GetEntity()); ApplyVisibility(prim, true); Log("Hidden " + name); }
                    else { m_Hidden.erase(prim.GetEntity()); ApplyVisibility(prim, false); Log("Shown " + name); }
                    return;
                }
            }
            Log("prim not found: " + arg);
        }
        else
        {
            Log("unknown command: " + cmd + " (type help)");
        }
    }

    void DrawConsolePanel()
    {
        ImGui::Begin("Console");
        if (ImGui::SmallButton("Clear"))
            m_Log.clear();
        ImGui::SameLine();
        ImGui::TextDisabled("type 'help' + Enter");

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.f, 0.f, 0.f, 1.f));
        ImGui::BeginChild("ConsoleScroll", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()), true, ImGuiWindowFlags_HorizontalScrollbar);
        for (const std::string& line : m_Log)
            ImGui::TextUnformatted(line.c_str());
        if (m_LogScroll)
        {
            ImGui::SetScrollHereY(1.f);
            m_LogScroll = false;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        ImGui::PushItemWidth(-1);
        const bool enter = ImGui::InputText("##cmd", m_ConsoleInput, sizeof(m_ConsoleInput), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::PopItemWidth();
        const ImVec2 inputMin = ImGui::GetItemRectMin();
        const ImVec2 inputMax = ImGui::GetItemRectMax();
        if (enter && m_ConsoleInput[0])
        {
            m_ConsoleHistory.push_back(m_ConsoleInput);
            m_HistoryPos = 0;
            ExecuteCommand(m_ConsoleInput);
            m_ConsoleInput[0] = 0;
        }
        if (ImGui::IsItemActive() && !m_ConsoleHistory.empty())
        {
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
            {
                m_HistoryPos = std::min(m_HistoryPos + 1, m_ConsoleHistory.size());
                snprintf(m_ConsoleInput, sizeof(m_ConsoleInput), "%s", m_ConsoleHistory[m_ConsoleHistory.size() - m_HistoryPos].c_str());
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
            {
                if (m_HistoryPos > 1)
                {
                    m_HistoryPos--;
                    snprintf(m_ConsoleInput, sizeof(m_ConsoleInput), "%s", m_ConsoleHistory[m_ConsoleHistory.size() - m_HistoryPos].c_str());
                }
                else
                {
                    m_HistoryPos = 0;
                    m_ConsoleInput[0] = 0;
                }
            }
        }

        if (ImGui::IsItemActive() && m_ConsoleInput[0])
        {
            const auto sugg = CommandSuggestions(m_ConsoleInput);
            if (!sugg.empty())
            {
                const float h = ImGui::GetTextLineHeightWithSpacing() * float(std::min<size_t>(sugg.size(), 6)) + 8;
                ImGui::SetNextWindowPos(ImVec2(inputMin.x, inputMin.y - h));
                ImGui::SetNextWindowSize(ImVec2(inputMax.x - inputMin.x, h));
                ImGui::Begin("##cmdsugg", nullptr,
                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoFocusOnAppearing);
                for (const auto& s : sugg)
                    if (ImGui::Selectable(s.c_str()))
                        snprintf(m_ConsoleInput, sizeof(m_ConsoleInput), "%s", s.c_str());
                ImGui::End();
            }
        }
        ImGui::End();
    }

private:
    BindlessRayTracing m_Rt;
    bool m_RtReady = false;
    bool m_RtEnabled = true;
    ecs::Stage m_Stage;
    std::filesystem::path m_StageFile;
    std::filesystem::path m_RootDir;
    std::filesystem::path m_BrowseDir;
    std::filesystem::path m_BrowseSelection;
    char m_SaveName[256] = {};
    bool m_ShowOpenDialog = false;
    bool m_ShowSaveDialog = false;
    entt::entity m_Selected = entt::null;
    std::unordered_map<entt::entity, std::string> m_AddedObjects;
    std::unordered_map<std::string, ecs::TransformAttribute> m_LastSynced;
    struct MaterialAssetRef { std::string model; std::string mat; std::filesystem::file_time_type time; std::filesystem::file_time_type liveTime; bool hadLive = false; };
    std::unordered_map<std::string, MaterialAssetRef> m_MaterialAssets;
    std::unordered_map<entt::entity, ecs::TransformAttribute> m_PrePlayTransforms;
    std::vector<TransformChange> m_UndoStack;
    std::vector<TransformChange> m_RedoStack;
    std::vector<std::string> m_Log;
    bool m_LogScroll = false;
    bool m_DockInitialized = false;
    std::vector<std::filesystem::path> m_Archtypes;
    std::vector<std::filesystem::path> m_Models;

    app::FirstPersonCamera m_Camera;
    float m_TitleTimer = 0.f;
    char m_ConsoleInput[256] = {};
    std::set<entt::entity> m_Hidden;
    bool m_Playing = false;
    dm::float3 m_PrevCamPos = dm::float3(0.f);
    dm::float3 m_PrevCamTarget = dm::float3(0.f);
    int m_GizmoHover = 0;
    int m_GizmoActive = 0;
    bool m_GizmoLocal = false;
    char m_ContentFilter[128] = {};
    std::vector<std::string> m_ConsoleHistory;
    size_t m_HistoryPos = 0;
    bool m_Dirty = false;
    std::string m_ConfirmAction;
    std::filesystem::path m_ConfirmPath;
    engine::ScriptSystem m_Scripts;
    std::filesystem::path m_ProjectRoot;
    std::string m_ProjectName;
    std::filesystem::path m_WorkspaceRoot;
    bool m_LauncherActive = false;
    std::vector<std::filesystem::path> m_RecentProjects;

    std::filesystem::path StagesDir() const
    {
        return m_ProjectRoot.empty() ? m_RootDir / "stages" : m_ProjectRoot / "stages";
    }
    std::filesystem::path AssetsDir() const
    {
        return m_ProjectRoot.empty() ? m_RootDir / "media" : m_ProjectRoot / "assets";
    }
    std::filesystem::path ScriptsDir() const
    {
        return m_ProjectRoot.empty() ? m_RootDir / "scripts" : m_ProjectRoot / "scripts";
    }
    ImVec2 m_DragStartMouse = ImVec2(0.f, 0.f);
    ecs::TransformAttribute m_DragStartTransform;
    entt::entity m_DragEntity = entt::null;
    dm::float3 m_DragStartCamTarget = dm::float3(0.f);
    bool m_SsaoEnabled = true;
    bool m_BloomEnabled = true;
    bool m_ToneMappingEnabled = true;
    bool m_ShadowDenoiseEnabled = true;
    bool m_NrdEnabled = true;
    bool m_Cmaa2Enabled = true;
    bool m_FsrEnabled = false;
    float m_FsrRenderScale = 0.67f;
    float m_FsrSharpness = 0.2f;
    float m_PadAxes[6] = {};
    bool m_PadButtons[16] = {};
    ImVec2 m_ViewportSize = ImVec2(800, 600);
    ImVec2 m_ViewportPos = ImVec2(0, 0);
    bool m_ViewportHovered = false;
    bool m_ViewportFocused = false;
};

#ifdef WIN32
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
#else
int main(int __argc, const char** __argv)
#endif
{
    if (!getenv("THRESHOLD_LAUNCHED"))
    {
        const std::string pm = (app::GetDirectoryWithExecutable() / "project_manager").generic_string();
#ifndef _WIN32
        execl(pm.c_str(), pm.c_str(), nullptr);
#else
        _execl(pm.c_str(), pm.c_str(), nullptr);
#endif
    }
    nvrhi::GraphicsAPI api = app::GetGraphicsAPIFromCommandLine(__argc, __argv);
    app::DeviceManager* deviceManager = app::DeviceManager::Create(api);

    app::DeviceCreationParameters deviceParams;
    deviceParams.enableRayTracingExtensions = true;
    deviceParams.startMaximized = true;
    if (!deviceManager->CreateWindowDeviceAndSwapChain(deviceParams, "Threshold Engine Editor"))
    {
        log::fatal("Cannot initialize a graphics device");
        return 1;
    }

    auto nativeFS = std::make_shared<vfs::NativeFileSystem>();
    auto rootFS = std::make_shared<vfs::RootFileSystem>();
    rootFS->mount("/shaders/donut", app::GetDirectoryWithExecutable() / "shaders/framework" / app::GetShaderTypeName(api));
    rootFS->mount("/shaders/app", app::GetDirectoryWithExecutable() / "shaders/editor" / app::GetShaderTypeName(api));
    auto shaderFactory = std::make_shared<engine::ShaderFactory>(deviceManager->GetDevice(), rootFS, "/shaders");

    auto editor = std::make_shared<EditorUI>(deviceManager);
    if (!editor->Init(shaderFactory))
    {
        log::fatal("Cannot initialize the editor");
        return 1;
    }

    deviceManager->AddRenderPassToBack(editor.get());
    deviceManager->RunMessageLoop();
    deviceManager->RemoveRenderPass(editor.get());

    editor.reset();
    shaderFactory.reset();
    deviceManager->Shutdown();
    delete deviceManager;
    return 0;
}
