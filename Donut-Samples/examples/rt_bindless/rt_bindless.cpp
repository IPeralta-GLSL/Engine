/*
* Copyright (c) 2014-2021, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/

#include <donut/app/ApplicationBase.h>
#include <donut/app/Camera.h>
#include <donut/engine/ShaderFactory.h>
#include <donut/engine/MaterialGraph.h>
#include <donut/engine/CommonRenderPasses.h>
#include <donut/engine/TextureCache.h>
#include <donut/engine/Scene.h>
#include <donut/engine/SceneGraph.h>
#include <donut/engine/BindingCache.h>
#include <donut/engine/View.h>
#include <donut/engine/FramebufferFactory.h>
#include <donut/render/BloomPass.h>
#include <donut/render/ToneMappingPasses.h>
#include <donut/render/Fsr3UpscalerPass.h>
#include "PhysicsWorld.h"
#include "CrashLog.h"
#include <donut/render/SkyPass.h>
#include <donut/render/SsaoPass.h>
#include <cstdio>
#include <cstdlib>
#include <donut/render/ForwardShadingPass.h>
#include <donut/render/DrawStrategy.h>
#include <donut/app/DeviceManager.h>
#include <donut/app/imgui_renderer.h>
#include <donut/ecs/Attribute.h>
#include <donut/ecs/Stage.h>
#include <donut/core/log.h>
#include <donut/core/vfs/VFS.h>
#include <donut/core/math/math.h>
#include <nvrhi/utils.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_set>

using namespace donut;
using namespace donut::math;

#include <donut/shaders/sky_cb.h>

#include "lighting_cb.h"
#include "shadow_cb.h"
#include "cmaa2_pass.h"
#include "NrdPass.h"

static const char* g_WindowTitle = "Threshold Engine: Bindless Ray Tracing";

struct FrameConstants
{
    uint32_t frameIndex = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
    uint32_t pad2 = 0;
    dm::float4x4 prevViewProj = dm::float4x4::identity();
};

struct CompositeConstants
{
    float strength = 0.7f;
    float denVisSqrt = 0.f;
    float pad1 = 0.f;
    float pad2 = 0.f;
};

class StagePanelUI : public app::ImGui_Renderer
{
public:
    StagePanelUI(app::DeviceManager* deviceManager, ecs::Stage& stage)
        : ImGui_Renderer(deviceManager)
        , m_Stage(stage)
    {
        ImGui::GetIO().IniFilename = nullptr;

        ImGuiStyle& style = ImGui::GetStyle();
        style.Colors[ImGuiCol_Header] = ImVec4(0.18f, 0.52f, 0.24f, 1.00f);
        style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.25f, 0.66f, 0.31f, 1.00f);
        style.Colors[ImGuiCol_HeaderActive] = ImVec4(0.14f, 0.42f, 0.19f, 1.00f);
        style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.18f, 0.52f, 0.24f, 1.00f);
        style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.25f, 0.66f, 0.31f, 1.00f);
        style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.42f, 0.19f, 1.00f);

        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (prim.HasAttribute<ecs::TransformAttribute>())
            {
                m_Selected = prim.GetEntity();
                break;
            }
        }
    }

    void SetCamera(const dm::float4x4& viewProj, const dm::float3& cameraPos)
    {
        m_ViewProj = viewProj;
        m_CameraPos = cameraPos;
        m_HasCamera = true;
    }

    void SetStageFile(const std::filesystem::path& path)
    {
        m_StageFile = path;
        std::error_code ec;
        m_StageFileTime = std::filesystem::last_write_time(path, ec);
        m_HasStageFileTime = !ec;
    }

    bool ReloadStage()
    {
        if (m_StageFile.empty())
            return false;

        if (!m_Stage.Load(m_StageFile))
        {
            log::warning("Failed to reload stage '%s'", m_StageFile.generic_string().c_str());
            return false;
        }

        std::error_code ec;
        m_StageFileTime = std::filesystem::last_write_time(m_StageFile, ec);
        m_HasStageFileTime = !ec;

        m_Selected = entt::null;
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            m_Selected = prim.GetEntity();
            break;
        }

        log::info("Stage reloaded: %s", m_StageFile.generic_string().c_str());
        return true;
    }

    bool SaveStage()
    {
        if (m_StageFile.empty())
            return false;

        if (!m_Stage.Save(m_StageFile))
        {
            log::warning("Failed to save stage '%s'", m_StageFile.generic_string().c_str());
            return false;
        }

        std::error_code ec;
        m_StageFileTime = std::filesystem::last_write_time(m_StageFile, ec);
        m_HasStageFileTime = !ec;

        log::info("Stage saved: %s", m_StageFile.generic_string().c_str());
        return true;
    }

    void Animate(float elapsedTimeSeconds) override
    {
        ImGui_Renderer::Animate(elapsedTimeSeconds);

        if (m_StageFile.empty())
            return;

        m_ReloadPollTimer += elapsedTimeSeconds;
        if (m_ReloadPollTimer < 0.25f)
            return;
        m_ReloadPollTimer = 0.f;

        std::error_code ec;
        const auto fileTime = std::filesystem::last_write_time(m_StageFile, ec);
        if (ec)
            return;

        if (!m_HasStageFileTime || fileTime != m_StageFileTime)
            ReloadStage();
    }

    bool MouseButtonUpdate(int button, int action, int mods) override
    {
        bool consumed = app::ImGui_Renderer::MouseButtonUpdate(button, action, mods);
        if (button == 0)
        {
            if (action == 1)
            {
                if (m_GizmoHover != 0)
                    consumed = true;
            }
            else if (action == 0)
            {
                if (m_GizmoActive != 0)
                {
                    m_GizmoActive = 0;
                    consumed = true;
                }
            }
        }
        return consumed || (m_GizmoActive != 0);
    }

    bool MousePosUpdate(double xpos, double ypos) override
    {
        bool consumed = app::ImGui_Renderer::MousePosUpdate(xpos, ypos);
        return consumed || (m_GizmoActive != 0);
    }

protected:
    void buildUI() override
    {
        const ImGuiIO& io = ImGui::GetIO();
        const ImVec2 display = io.DisplaySize;
        const float topBarHeight = 34.f;
        const float panelWidth = 320.f;
        const float panelHeight = display.y - topBarHeight;
        const float hierarchyHeight = panelHeight * 0.42f;
        const float panelX = display.x - panelWidth;

        const ImGuiWindowFlags panelFlags =
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoBringToFrontOnFocus;

        ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
        ImGui::SetNextWindowSize(ImVec2(display.x, topBarHeight));
        ImGui::Begin("##EditorTopBar", nullptr, panelFlags | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar);
        ImGui::TextUnformatted("Engine Editor");
        ImGui::SameLine();
        ImGui::TextDisabled("|  %s  |  %zu prims  |  %.1f FPS", m_Stage.GetName().c_str(), m_Stage.GetPrimCount(), io.Framerate);
        ImGui::SameLine();
        if (ImGui::Button("Save Stage"))
            SaveStage();
        ImGui::SameLine();
        if (ImGui::Button("Reload (F5)"))
            ReloadStage();
        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2(panelX, topBarHeight));
        ImGui::SetNextWindowSize(ImVec2(panelWidth, hierarchyHeight));
        ImGui::Begin("Hierarchy", nullptr, panelFlags);
        for (ecs::Prim prim : m_Stage.GetPrims())
        {
            if (!prim.IsValid())
                continue;

            std::string label;
            if (prim.HasAttribute<ecs::NameAttribute>())
                label = prim.GetAttribute<ecs::NameAttribute>().value;
            else
                label = "Prim " + std::to_string(uint32_t(prim.GetEntity()));

            const bool selected = (m_Selected == prim.GetEntity());
            ImGui::PushID(int(uint32_t(prim.GetEntity())));
            if (ImGui::Selectable(label.c_str(), selected))
                m_Selected = prim.GetEntity();
            ImGui::PopID();
        }
        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2(panelX, topBarHeight + hierarchyHeight));
        ImGui::SetNextWindowSize(ImVec2(panelWidth, panelHeight - hierarchyHeight));
        ImGui::Begin("Details", nullptr, panelFlags);
        ecs::Prim selectedPrim;
        if (m_Selected != entt::null)
            selectedPrim = ecs::Prim(m_Stage.GetRegistry(), m_Selected);

        if (!selectedPrim.IsValid())
        {
            ImGui::TextDisabled("Select a Prim in the Hierarchy.");
        }
        else
        {
            DrawDetails(selectedPrim);
        }
        ImGui::End();

        ImGui::GetForegroundDrawList()->AddText(
            ImVec2(10.f, topBarHeight + 8.f),
            IM_COL32(210, 210, 210, 200), "Viewport");

        DrawGizmo(display);
    }

private:
    static bool InputStringField(const char* label, std::string& value)
    {
        char buffer[512];
        const size_t length = std::min(value.size(), sizeof(buffer) - 1);
        memcpy(buffer, value.data(), length);
        buffer[length] = '\0';
        if (ImGui::InputText(label, buffer, sizeof(buffer)))
        {
            value = buffer;
            return true;
        }
        return false;
    }

    template<typename T, typename Editor>
    void DrawAttributeSection(ecs::Prim prim, const char* name, Editor editor)
    {
        if (!prim.HasAttribute<T>())
            return;

        ImGui::PushID(name);
        if (ImGui::CollapsingHeader(name, ImGuiTreeNodeFlags_DefaultOpen))
        {
            T& attribute = prim.GetAttribute<T>();
            editor(attribute);
            ImGui::Spacing();
            if (ImGui::Button("Remove Attribute"))
                ecs::AttributeRegistry::Get().Remove(prim.GetRegistry(), prim.GetEntity(), name);
        }
        ImGui::PopID();
    }

    void DrawDetails(ecs::Prim prim)
    {
        entt::entity entity = prim.GetEntity();

        ImGui::Text("Prim: %s", prim.HasAttribute<ecs::NameAttribute>()
            ? prim.GetAttribute<ecs::NameAttribute>().value.c_str()
            : "(unnamed)");
        ImGui::SameLine();
        ImGui::TextDisabled("#%u", uint32_t(entity));
        ImGui::Separator();

        if (ImGui::Button("+ Add Attribute"))
            ImGui::OpenPopup("AddAttributePopup");

        if (ImGui::BeginPopup("AddAttributePopup"))
        {
            bool any = false;
            for (const std::string& name : ecs::AttributeRegistry::Get().GetAttributeNames())
            {
                if (ecs::AttributeRegistry::Get().Has(m_Stage.GetRegistry(), entity, name))
                    continue;
                any = true;
                if (ImGui::MenuItem(name.c_str()))
                    ecs::AttributeRegistry::Get().AddDefault(m_Stage.GetRegistry(), entity, name);
            }
            if (!any)
                ImGui::TextDisabled("All attributes present");
            ImGui::EndPopup();
        }

        ImGui::Separator();

        DrawAttributeSection<ecs::NameAttribute>(prim, "Name", [](ecs::NameAttribute& a) { InputStringField("Name", a.value); });
        DrawAttributeSection<ecs::TagAttribute>(prim, "Tag", [](ecs::TagAttribute& a) { InputStringField("Tag", a.value); });
        DrawAttributeSection<ecs::TransformAttribute>(prim, "Transform", [](ecs::TransformAttribute& a)
        {
            ImGui::DragFloat3("Translation", &a.translation.x, 0.05f);
            ImGui::DragFloat4("Rotation", &a.rotation.x, 0.01f);
            ImGui::DragFloat3("Scaling", &a.scaling.x, 0.05f);
        });
        DrawAttributeSection<ecs::CameraAttribute>(prim, "Camera", [](ecs::CameraAttribute& a)
        {
            ImGui::DragFloat3("Position", &a.position.x, 0.05f);
            ImGui::DragFloat3("Target", &a.target.x, 0.05f);
            ImGui::DragFloat3("Up", &a.up.x, 0.05f);
            ImGui::DragFloat("FOV (deg)", &a.fovDegrees, 0.5f, 1.f, 179.f);
            ImGui::DragFloat("Near", &a.zNear, 0.001f, 0.001f, 10.f);
            ImGui::DragFloat("Far", &a.zFar, 1.f, 1.f, 100000.f);
        });
        DrawAttributeSection<ecs::DirectionalLightAttribute>(prim, "DirectionalLight", [](ecs::DirectionalLightAttribute& a)
        {
            ImGui::DragFloat3("Direction", &a.direction.x, 0.01f);
            ImGui::DragFloat3("Color", &a.color.x, 0.01f);
            ImGui::DragFloat("Irradiance", &a.irradiance, 0.05f, 0.f, 100.f);
            ImGui::DragFloat("Angular Size", &a.angularSize, 0.01f, 0.1f, 90.f);
        });
        DrawAttributeSection<ecs::SkyAttribute>(prim, "Sky", [](ecs::SkyAttribute& a)
        {
            ImGui::DragFloat3("Sky Color", &a.skyColor.x, 0.01f);
            ImGui::DragFloat3("Horizon Color", &a.horizonColor.x, 0.01f);
            ImGui::DragFloat3("Ground Color", &a.groundColor.x, 0.01f);
            ImGui::DragFloat("Brightness", &a.brightness, 0.005f, 0.f, 10.f);
            ImGui::DragFloat("Horizon Size", &a.horizonSize, 0.5f, 0.f, 90.f);
            ImGui::DragFloat("Glow Size", &a.glowSize, 0.1f, 0.f, 90.f);
            ImGui::DragFloat("Glow Intensity", &a.glowIntensity, 0.01f, 0.f, 1.f);
            ImGui::DragFloat("Glow Sharpness", &a.glowSharpness, 0.1f, 1.f, 10.f);
        });
        DrawAttributeSection<ecs::ModelAttribute>(prim, "Model", [](ecs::ModelAttribute& a) { InputStringField("Path", a.path); });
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

    bool ProjectPoint(const dm::float3& world, ImVec2& out, const ImVec2& display) const
    {
        if (!m_HasCamera)
            return false;
        dm::float4 clip = dm::float4(world, 1.f) * m_ViewProj;
        if (clip.w <= 1e-4f)
            return false;
        dm::float3 ndc = dm::float3(clip.x, clip.y, clip.z) / clip.w;
        out = ImVec2((ndc.x * 0.5f + 0.5f) * display.x, (1.f - (ndc.y * 0.5f + 0.5f)) * display.y);
        return true;
    }

    void DrawGizmo(const ImVec2& display)
    {
        if (!m_HasCamera || m_Selected == entt::null)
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

        ImVec2 origin;
        if (!ProjectPoint(transform.translation, origin, display))
        {
            m_GizmoHover = 0;
            return;
        }

        const float distanceToCamera = dm::length(transform.translation - m_CameraPos);
        const float worldSize = std::max(0.25f, distanceToCamera * 0.12f);

        const dm::float3 axes[3] = { dm::float3(1.f, 0.f, 0.f), dm::float3(0.f, 1.f, 0.f), dm::float3(0.f, 0.f, 1.f) };

        ImVec2 ends[3];
        bool endValid[3] = { false, false, false };
        for (int i = 0; i < 3; i++)
        {
            ImVec2 projected;
            if (ProjectPoint(transform.translation + axes[i] * worldSize, projected, display))
            {
                ends[i] = projected;
                endValid[i] = true;
            }
        }

        const ImVec2 mouse = ImGui::GetIO().MousePos;
        ImDrawList* drawList = ImGui::GetForegroundDrawList();

        int hover = 0;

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
                    if (!ProjectPoint(transform.translation + (u * std::cos(angle) + v * std::sin(angle)) * (worldSize * 0.78f), projected, display))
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
                if (!ProjectPoint(transform.translation + (u * std::cos(angle) + v * std::sin(angle)) * (worldSize * 0.78f), projected, display))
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

        for (int i = 0; i < 3; i++)
        {
            if (!endValid[i])
                continue;

            const bool translateHighlighted = (m_GizmoHover == 1 + i || m_GizmoActive == 1 + i);
            const bool scaleHighlighted = (m_GizmoHover == 7 + i || m_GizmoActive == 7 + i);

            drawList->AddLine(origin, ends[i], AxisColor(i, translateHighlighted), translateHighlighted ? 3.f : 2.f);

            const float dirX = ends[i].x - origin.x;
            const float dirY = ends[i].y - origin.y;
            const float dirLength = std::sqrt(dirX * dirX + dirY * dirY);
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

            const float sx = origin.x + dirX * 1.15f;
            const float sy = origin.y + dirY * 1.15f;
            drawList->AddRectFilled(ImVec2(sx - 5.f, sy - 5.f), ImVec2(sx + 5.f, sy + 5.f), AxisColor(i, scaleHighlighted));
        }

        if (hover != 0 && m_GizmoActive == 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_GizmoActive = hover;
            m_DragStartMouse = mouse;
            m_DragStartTransform = transform;
            m_DragEntity = m_Selected;
        }

        if (m_GizmoActive == 0 || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
            return;

        const int mode = (m_GizmoActive - 1) / 3;
        const int axisIndex = (m_GizmoActive - 1) % 3;
        const float deltaX = mouse.x - m_DragStartMouse.x;
        const float deltaY = mouse.y - m_DragStartMouse.y;

        if (mode == 1)
        {
            const float startAngle = std::atan2(m_DragStartMouse.y - origin.y, m_DragStartMouse.x - origin.x);
            const float currentAngle = std::atan2(mouse.y - origin.y, mouse.x - origin.x);
            float angleDelta = currentAngle - startAngle;
            while (angleDelta > dm::PI_f)
                angleDelta -= 2.f * dm::PI_f;
            while (angleDelta < -dm::PI_f)
                angleDelta += 2.f * dm::PI_f;

            const dm::quaternion<float> startRotation = dm::quaternion<float>::fromXYZW(m_DragStartTransform.rotation);
            const dm::quaternion<float> deltaRotation = dm::rotationQuat(axes[axisIndex], angleDelta);
            const dm::quaternion<float> result = dm::normalize(MultiplyQuat(deltaRotation, startRotation));
            transform.rotation = dm::float4(result.x, result.y, result.z, result.w);
            m_GizmoDirty = true;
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
            m_GizmoDirty = true;
        }
        else
        {
            const float factor = std::max(0.05f, 1.f + projectedDelta / dirLength);
            transform.scaling[axisIndex] = std::max(0.01f, m_DragStartTransform.scaling[axisIndex] * factor);
            m_GizmoDirty = true;
        }
    }

    ecs::Stage& m_Stage;
    entt::entity m_Selected = entt::null;

    std::filesystem::path m_StageFile;
    std::filesystem::file_time_type m_StageFileTime{};
    bool m_HasStageFileTime = false;
    float m_ReloadPollTimer = 0.f;

    dm::float4x4 m_ViewProj;
    dm::float3 m_CameraPos = dm::float3(0.f);
    bool m_HasCamera = false;

    int m_GizmoHover = 0;
    int m_GizmoActive = 0;
    bool m_GizmoDirty = false;
    ImVec2 m_DragStartMouse = ImVec2(0.f, 0.f);
    ecs::TransformAttribute m_DragStartTransform;
    entt::entity m_DragEntity = entt::null;
};

class BindlessRayTracing : public app::ApplicationBase
{
private:
	std::shared_ptr<vfs::RootFileSystem> m_RootFS;

    nvrhi::ShaderLibraryHandle m_ShaderLibrary;
    nvrhi::rt::PipelineHandle m_RayPipeline;
    nvrhi::rt::ShaderTableHandle m_ShaderTable;
    nvrhi::ShaderHandle m_ComputeShader;
    nvrhi::ComputePipelineHandle m_ComputePipeline;
    nvrhi::CommandListHandle m_CommandList;
    nvrhi::BindingLayoutHandle m_BindingLayout;
    nvrhi::BindingLayoutHandle m_BindlessLayout;

    nvrhi::rt::AccelStructHandle m_TopLevelAS;

    nvrhi::BufferHandle m_ConstantBuffer;
    nvrhi::BufferHandle m_SkyCB;
    nvrhi::BufferHandle m_FrameCB;
    render::SkyParameters m_SkyParams;
    std::unordered_set<std::string> m_HiddenModels;
    float m_FovRad = dm::PI_f * 0.25f;
    bool m_SunEnabled = true;
    bool m_SkyEnabled = true;

    nvrhi::TextureHandle m_DepthHistory[2];
    nvrhi::TextureHandle m_Moments[2];
    nvrhi::BindingSetHandle m_BindingSet;
    int m_HistoryIndex = 0;
    bool m_HasPrevViewProj = false;
    dm::float4x4 m_PrevViewProj;
    dm::float4x4 m_PrevClipToView;
    dm::float4x4 m_PrevWorldToView;
    dm::float4x4 m_PrevProjection;

    std::shared_ptr<engine::ShaderFactory> m_ShaderFactory;
    std::shared_ptr<engine::DescriptorTableManager> m_DescriptorTable;
    std::unique_ptr<engine::Scene> m_Scene;
    nvrhi::TextureHandle m_ColorBuffer;
    nvrhi::TextureHandle m_LdrColor;
    nvrhi::TextureHandle m_GBufferDepth;
    nvrhi::TextureHandle m_GBufferNormal;
    nvrhi::TextureHandle m_AmbientOcclusion;
    nvrhi::TextureHandle m_DirectBuffer;
    nvrhi::TextureHandle m_VisBuffer;
    nvrhi::TextureHandle m_GeomNormal;
    nvrhi::TextureHandle m_ReprojMap;
    nvrhi::TextureHandle m_ShadowMask;
    nvrhi::TextureHandle m_TileMeta;
    nvrhi::TextureHandle m_DenoiseBuffer[3];
    std::unique_ptr<render::SsaoPass> m_SsaoPass;
    render::SsaoParameters m_SsaoParams;
    nvrhi::BufferHandle m_ReprojectCB;
    nvrhi::BufferHandle m_BitpackCB;
    nvrhi::BufferHandle m_TemporalCB;
    nvrhi::BufferHandle m_AtrousCB[3];
    nvrhi::BindingLayoutHandle m_ReprojectLayout;
    nvrhi::ShaderHandle m_ReprojectShader;
    nvrhi::ComputePipelineHandle m_ReprojectPipeline;
    nvrhi::BindingSetHandle m_ReprojectBindingSet[2];
    nvrhi::BindingLayoutHandle m_BitpackLayout;
    nvrhi::ShaderHandle m_BitpackShader;
    nvrhi::ComputePipelineHandle m_BitpackPipeline;
    nvrhi::BindingSetHandle m_BitpackBindingSet;
    nvrhi::BindingLayoutHandle m_TemporalLayout;
    nvrhi::ShaderHandle m_TemporalShader;
    nvrhi::ComputePipelineHandle m_TemporalPipeline;
    nvrhi::BindingSetHandle m_TemporalBindingSet[2];
    nvrhi::BindingLayoutHandle m_DenoiseLayout;
    nvrhi::ShaderHandle m_DenoiseShader;
    nvrhi::ComputePipelineHandle m_DenoisePipeline;
    nvrhi::BindingSetHandle m_DenoiseBindingSet[3];
    nvrhi::BindingLayoutHandle m_CompositeLayout;
    nvrhi::ShaderHandle m_CompositeShader;
    nvrhi::ComputePipelineHandle m_CompositePipeline;
    nvrhi::BufferHandle m_CompositeCB;
    nvrhi::BindingSetHandle m_CompositeBindingSet;
    nvrhi::BindingSetHandle m_CompositeNoDenoiseBindingSet;
    nvrhi::BindingSetHandle m_CompositeNrdBindingSet;
    std::shared_ptr<engine::FramebufferFactory> m_HdrFramebuffer;
    std::shared_ptr<engine::FramebufferFactory> m_LdrFramebuffer;
    std::unique_ptr<render::BloomPass> m_BloomPass;
    std::unique_ptr<render::ToneMappingPass> m_ToneMappingPass;
    std::unique_ptr<Cmaa2Pass> m_Cmaa2;
    bool m_EnableCmaa2 = false;
    bool m_EnableSsao = true;
    bool m_EnableBloom = true;
    bool m_EnableToneMapping = true;
    bool m_EnableShadowDenoise = true;
    bool m_EnableNrd = true;
    NrdPass m_Nrd;
    nvrhi::TextureHandle m_NrdNormalRoughness;
    nvrhi::TextureHandle m_NrdPenumbra;
    nvrhi::TextureHandle m_NrdShadow;
    nvrhi::TextureHandle m_NrdTranslucency;
    nvrhi::TextureHandle m_ShadowBlurred;
    nvrhi::BufferHandle m_ShadowBlurCB;
    nvrhi::BindingLayoutHandle m_ShadowBlurLayout;
    nvrhi::ComputePipelineHandle m_ShadowBlurPipeline;
    nvrhi::BindingSetHandle m_ShadowBlurBindingSet;
    nvrhi::BindingSetHandle m_CompositeCustomBindingSet;
    nvrhi::BindingSetHandle m_CompositeRawBindingSet;
    bool m_EnableCustomShadow = false;
    bool m_UseRawShadow = true;
    nvrhi::TextureHandle m_NrdMV;
    nrd::Identifier m_NrdSigmaId = 0;
    nrd::Identifier m_NrdReblurId = 1;
    nvrhi::TextureHandle m_ReblurSpecIn;
    nvrhi::TextureHandle m_ReblurSpecOut;
    nvrhi::TextureHandle m_SpecFactor;
    app::FirstPersonCamera m_Camera;
    engine::PlanarView m_View;
    std::shared_ptr<engine::DirectionalLight> m_SunLight;
    std::unique_ptr<engine::BindingCache> m_BindingCache;

    bool m_EnableFsr = false;
    float m_FsrRenderScale = 0.67f;
    float m_FsrSharpness = 0.2f;
    std::unique_ptr<render::Fsr3UpscalerPass> m_Fsr3;
    nvrhi::TextureHandle m_FsrHdrOutput;
    nvrhi::TextureHandle m_FsrDeviceDepth;
    std::shared_ptr<engine::FramebufferFactory> m_FsrHdrFramebuffer;
    engine::PlanarView m_FsrDisplayView;
    dm::float2 m_FsrJitter = dm::float2(0.f);
    dm::float2 m_FsrPrevJitter = dm::float2(0.f);
    uint32_t m_FsrJitterIndex = 0;
    nvrhi::BindingLayoutHandle m_FsrDepthLayout;
    nvrhi::ComputePipelineHandle m_FsrDepthPipeline;

    std::vector<std::shared_ptr<engine::Light>> m_AddedLights;
    std::unordered_map<std::string, std::shared_ptr<engine::SceneGraphNode>> m_AddedNodes;
    uint32_t m_PrimitiveCounter = 0;
    std::unordered_map<std::string, int> m_PrimitiveTypes;
#ifdef DONUT_WITH_JOLT
    PhysicsWorld m_Physics;
    std::unordered_map<std::string, uint32_t> m_PhysicsBodies;
#endif
    bool m_PhysicsEnabled = false;

    std::unique_ptr<render::ForwardShadingPass> m_ForwardPass;
    std::unique_ptr<render::InstancedOpaqueDrawStrategy> m_OpaqueDrawStrategy;
    std::unique_ptr<render::TransparentDrawStrategy> m_TransparentDrawStrategy;
    std::unique_ptr<render::SkyPass> m_RasterSkyPass;
    std::shared_ptr<engine::FramebufferFactory> m_RasterFramebuffer;
    nvrhi::TextureHandle m_RasterColor;
    nvrhi::TextureHandle m_RasterDepth;
    engine::PlanarView m_RasterView;

    std::unique_ptr<ecs::Stage> m_EcsStage;
    std::filesystem::path m_CurrentModelPath;
    std::shared_ptr<StagePanelUI> m_StageUI;
    bool m_StageUIAdded = false;

    bool m_EnableAnimations = false;
    float m_WallclockTime = 0.f;

public:
    using ApplicationBase::ApplicationBase;

    void SetCmaa2Enabled(bool enabled) { m_EnableCmaa2 = enabled; }
    void SetAnimationsEnabled(bool enabled) { m_EnableAnimations = enabled; }
    void SetSsaoEnabled(bool enabled) { m_EnableSsao = enabled; }
    void SetBloomEnabled(bool enabled) { m_EnableBloom = enabled; }
    void SetToneMappingEnabled(bool enabled) { m_EnableToneMapping = enabled; }
    void SetShadowDenoiseEnabled(bool enabled) { m_EnableShadowDenoise = enabled; }
    void SetNrdEnabled(bool enabled) { m_EnableNrd = enabled; }
    void SetFsrEnabled(bool enabled)
    {
        if (m_EnableFsr != enabled)
        {
            m_EnableFsr = enabled;
            BackBufferResizing();
        }
    }
    void SetFsrRenderScale(float scale)
    {
        if (m_FsrRenderScale != scale)
        {
            m_FsrRenderScale = scale;
            BackBufferResizing();
        }
    }
    void SetFsrSharpness(float sharpness) { m_FsrSharpness = sharpness; }

    std::string AddPointLight(const dm::float3& position, const dm::float3& color = dm::float3(1.f), float intensity = 30.f, float range = 12.f)
    {
        if (!m_Scene)
            return {};
        auto light = std::make_shared<engine::PointLight>();
        light->color = color;
        light->intensity = intensity;
        light->radius = 0.05f;
        light->range = range;
        auto node = m_Scene->GetSceneGraph()->AttachLeafNode(m_Scene->GetSceneGraph()->GetRootNode(), light);
        const std::string name = "PointLight_" + std::to_string(m_AddedLights.size());
        node->SetName(name);
        light->SetPosition(dm::double3(position));
        m_AddedLights.push_back(light);
        m_AddedNodes[name] = node;
        return name;
    }

    std::string AddDirectionalLight(const dm::float3& direction, const dm::float3& color = dm::float3(1.f), float irradiance = 2.f)
    {
        if (!m_Scene)
            return {};
        auto light = std::make_shared<engine::DirectionalLight>();
        light->color = color;
        light->irradiance = irradiance;
        light->angularSize = 0.53f;
        auto node = m_Scene->GetSceneGraph()->AttachLeafNode(m_Scene->GetSceneGraph()->GetRootNode(), light);
        const std::string name = "DirectionalLight_" + std::to_string(m_AddedLights.size());
        node->SetName(name);
        light->SetDirection(dm::double3(direction));
        m_AddedLights.push_back(light);
        m_AddedNodes[name] = node;
        return name;
    }

    void SetObjectTransform(const std::string& name, const dm::float3& translation, const dm::float4& rotation, const dm::float3& scaling)
    {
        auto it = m_AddedNodes.find(name);
        if (it == m_AddedNodes.end() || !it->second)
            return;
        const dm::double3 t(translation);
        const dm::dquat r(rotation.w, rotation.x, rotation.y, rotation.z);
        const dm::double3 s(scaling);
        it->second->SetTransform(&t, &r, &s);
    }

    void SetFovDegrees(float deg) { m_FovRad = deg * dm::PI_f / 180.f; }
    float GetFovRadians() const { return m_FovRad; }

    void SetModelTransform(const std::string& name, const dm::float3& translation, const dm::float4& rotation, const dm::float3& scaling)
    {
        if (m_EcsStage)
        {
            for (ecs::Prim prim : m_EcsStage->GetPrims())
            {
                if (prim.HasAttribute<ecs::NameAttribute>() && prim.GetAttribute<ecs::NameAttribute>().value == name &&
                    prim.HasAttribute<ecs::TransformAttribute>())
                {
                    auto& t = prim.GetAttribute<ecs::TransformAttribute>();
                    t.translation = translation;
                    t.rotation = rotation;
                    t.scaling = scaling;
                    break;
                }
            }
        }
        const dm::double3 t(translation);
        const dm::dquat r(rotation.w, rotation.x, rotation.y, rotation.z);
        const dm::double3 s(scaling);
        m_Scene->GetSceneGraph()->GetRootNode()->SetTransform(&t, &r, &s);
        m_CommandList->open();
        m_Scene->Refresh(m_CommandList, GetFrameIndex());
        BuildTLAS(m_CommandList, GetFrameIndex());
        m_CommandList->close();
        GetDevice()->executeCommandList(m_CommandList);
    }

    void SetObjectVisible(const std::string& name, bool visible)
    {
        auto it = m_AddedNodes.find(name);
        if (it != m_AddedNodes.end() && it->second)
        {
            if (visible)
                m_Scene->GetSceneGraph()->Attach(m_Scene->GetSceneGraph()->GetRootNode(), it->second);
            else
                m_Scene->GetSceneGraph()->Detach(it->second);
            return;
        }
        SetModelVisible(name, visible);
    }

    void RemoveObject(const std::string& name)
    {
        RemovePhysicsBody(name);
        auto it = m_AddedNodes.find(name);
        if (it != m_AddedNodes.end())
        {
            if (it->second)
                m_Scene->GetSceneGraph()->Detach(it->second);
            m_AddedNodes.erase(it);
        }
    }

    void SetPhysicsEnabled(bool enabled) { m_PhysicsEnabled = enabled; }

    void StepPhysics(float dt)
    {
#ifdef DONUT_WITH_JOLT
        if (m_PhysicsEnabled)
            m_Physics.Step(dt);
#endif
    }

    bool GetPhysicsBodyTransform(const std::string& name, dm::float3& pos, dm::float4& rot)
    {
#ifdef DONUT_WITH_JOLT
        auto it = m_PhysicsBodies.find(name);
        if (it != m_PhysicsBodies.end())
            return m_Physics.GetTransform(it->second, pos, rot);
#endif
        return false;
    }

    void SetPhysicsBodyTransform(const std::string& name, const dm::float3& pos, const dm::float4& rot)
    {
#ifdef DONUT_WITH_JOLT
        auto it = m_PhysicsBodies.find(name);
        if (it != m_PhysicsBodies.end())
            m_Physics.SetTransform(it->second, pos, rot);
#endif
    }

    void CreatePhysicsBody(const std::string& name, const dm::float3& pos, bool isStatic, float friction, float restitution)
    {
#ifdef DONUT_WITH_JOLT
        if (m_PhysicsBodies.count(name))
            return;
        auto typeIt = m_PrimitiveTypes.find(name);
        if (typeIt == m_PrimitiveTypes.end())
            return;
        const bool dynamic = !isStatic;
        uint32_t bodyId = PhysicsWorld::InvalidBody;
        switch (typeIt->second)
        {
        case 0: bodyId = m_Physics.AddBox(pos, dm::float3(0.5f), dynamic, friction, restitution); break;
        case 1: bodyId = m_Physics.AddSphere(pos, 0.5f, dynamic, friction, restitution); break;
        case 2: bodyId = m_Physics.AddBox(pos, dm::float3(0.5f, 0.01f, 0.5f), false, friction, restitution); break;
        case 3: bodyId = m_Physics.AddCylinder(pos, 0.5f, 0.5f, dynamic, friction, restitution); break;
        case 4: bodyId = m_Physics.AddCylinder(pos, 0.5f, 0.5f, dynamic, friction, restitution); break;
        default: break;
        }
        if (bodyId != PhysicsWorld::InvalidBody)
            m_PhysicsBodies[name] = bodyId;
#endif
    }

    void RemovePhysicsBody(const std::string& name)
    {
#ifdef DONUT_WITH_JOLT
        auto it = m_PhysicsBodies.find(name);
        if (it != m_PhysicsBodies.end())
        {
            m_Physics.RemoveBody(it->second);
            m_PhysicsBodies.erase(it);
        }
#endif
    }

    bool LoadStageFile(const std::filesystem::path& stagePath)
    {
        crashlog::Crumb("LoadStageFile: " + stagePath.generic_string());
        if (!m_EcsStage)
            m_EcsStage = std::make_unique<ecs::Stage>();
        if (!m_EcsStage->Load(stagePath))
            return false;
        crashlog::Crumb("LoadStageFile: stage loaded, detaching " + std::to_string(m_AddedNodes.size()) + " nodes");

        for (auto& [name, node] : m_AddedNodes)
        {
            if (node)
            {
                crashlog::Crumb("Detach node: " + name);
                m_Scene->GetSceneGraph()->Detach(node);
            }
        }
        crashlog::Crumb("LoadStageFile: detach done");
        m_AddedNodes.clear();
        m_AddedLights.clear();
        m_PrimitiveTypes.clear();
#ifdef DONUT_WITH_JOLT
        for (auto& [name, id] : m_PhysicsBodies)
            m_Physics.RemoveBody(id);
        m_PhysicsBodies.clear();
#endif

        const std::filesystem::path rootDir = app::GetDirectoryWithExecutable().parent_path();
        std::filesystem::path modelPath;
        bool modelReloaded = false;
        for (ecs::Prim prim : m_EcsStage->GetPrims())
        {
            if (prim.HasAttribute<ecs::ModelAttribute>())
            {
                modelPath = rootDir / prim.GetAttribute<ecs::ModelAttribute>().path;
                break;
            }
        }

        if (!modelPath.empty() && std::filesystem::exists(modelPath) && modelPath.lexically_normal() != m_CurrentModelPath.lexically_normal())
        {
            crashlog::Crumb("LoadStageFile: reloading model " + modelPath.generic_string());
            m_Scene.reset();
            m_TextureCache->Reset();
            GetDevice()->waitForIdle();
            GetDevice()->runGarbageCollection();
            auto nativeFS = std::make_shared<vfs::NativeFileSystem>();
            SetAsynchronousLoadingEnabled(false);
            BeginLoadingScene(nativeFS, modelPath);
            m_CurrentModelPath = modelPath;
            m_Scene->GetSceneGraph()->AttachLeafNode(m_Scene->GetSceneGraph()->GetRootNode(), m_SunLight);
            m_Scene->FinishedLoading(GetFrameIndex());
            m_CommandList->open();
            CreateAccelStructs(m_CommandList);
            m_CommandList->close();
            GetDevice()->executeCommandList(m_CommandList);
            m_ColorBuffer = nullptr;
            m_BindingCache->Clear();
            m_HasPrevViewProj = false;
            modelReloaded = true;
            crashlog::Crumb("LoadStageFile: model reloaded, instances=" + std::to_string(m_Scene->GetSceneGraph()->GetMeshInstances().size()));
        }

        for (ecs::Prim prim : m_EcsStage->GetPrims())
        {
            if (prim.HasAttribute<ecs::CameraAttribute>())
            {
                const auto& cam = prim.GetAttribute<ecs::CameraAttribute>();
                m_Camera.LookAt(cam.position, cam.target, cam.up);
            }
            if (prim.HasAttribute<ecs::DirectionalLightAttribute>())
            {
                const auto& light = prim.GetAttribute<ecs::DirectionalLightAttribute>();
                m_SunLight->SetDirection(dm::double3(light.direction));
                m_SunLight->color = light.color;
                m_SunLight->irradiance = light.irradiance;
                m_SunLight->angularSize = light.angularSize;
            }
        }

        if (modelReloaded)
            FrameCamera();

        return true;
    }

    std::string AddPrimitive(int type, const dm::float3& position, const std::string& texturePath = "")
    {
        crashlog::Crumb("AddPrimitive type=" + std::to_string(type));
        if (!m_Scene)
            return {};

        auto buffers = std::make_shared<engine::BufferGroup>();
        dm::box3 bounds(dm::float3(-0.5f), dm::float3(0.5f));
        GeneratePrimitiveMesh(type, *buffers, bounds);

        auto material = std::make_shared<engine::Material>();
        material->name = "PrototypeMaterial";
        material->useSpecularGlossModel = false;
        material->roughness = 0.8f;
        material->metalness = 0.f;
        material->enableBaseOrDiffuseTexture = true;
        material->baseOrDiffuseColor = dm::float3(1.f);

        auto geometry = std::make_shared<engine::MeshGeometry>();
        geometry->material = material;
        geometry->numVertices = uint32_t(buffers->positionData.size());
        geometry->numIndices = uint32_t(buffers->indexData.size());
        geometry->objectSpaceBounds = bounds;

        auto mesh = std::make_shared<engine::MeshInfo>();
        mesh->name = "Primitive_" + std::to_string(m_PrimitiveCounter++);
        mesh->buffers = buffers;
        mesh->geometries.push_back(geometry);
        mesh->objectSpaceBounds = bounds;
        mesh->totalVertices = geometry->numVertices;
        mesh->totalIndices = geometry->numIndices;

        auto instance = std::make_shared<engine::MeshInstance>(mesh);
        auto node = m_Scene->GetSceneGraph()->AttachLeafNode(m_Scene->GetSceneGraph()->GetRootNode(), instance);
        node->SetName(mesh->name);
        node->SetTranslation(dm::double3(position));
        m_AddedNodes[mesh->name] = node;

        m_PrimitiveTypes[mesh->name] = type;

        nvrhi::CommandListHandle cmd = GetDevice()->createCommandList();
        cmd->open();

        const std::filesystem::path rootDir = app::GetDirectoryWithExecutable().parent_path();
        const std::filesystem::path texPath = texturePath.empty()
            ? (rootDir / "media/prototype/Dark/texture_01.png")
            : (rootDir / texturePath);
        material->baseOrDiffuseTexture = m_TextureCache->LoadTextureFromFile(texPath, true, m_CommonPasses.get(), cmd);
        material->dirty = true;

        m_Scene->RefreshSceneGraph(GetFrameIndex());
        m_Scene->RefreshBuffers(cmd, GetFrameIndex());

        nvrhi::rt::AccelStructDesc blasDesc;
        GetMeshBlasDesc(*mesh, blasDesc);
        mesh->accelStruct = GetDevice()->createAccelStruct(blasDesc);
        nvrhi::utils::BuildBottomLevelAccelStruct(cmd, mesh->accelStruct, blasDesc);

        cmd->close();
        GetDevice()->executeCommandList(cmd);
        return mesh->name;
    }

private:
    static uint32_t NormalToSnorm8(const dm::float3& n)
    {
        auto pack = [](float v) -> uint32_t { return uint32_t(int(std::clamp(v, -1.f, 1.f) * 127.f)) & 0xffu; };
        return pack(n.x) | (pack(n.y) << 8) | (pack(n.z) << 16);
    }

    static void PrimVertex(engine::BufferGroup& b, const dm::float3& p, const dm::float3& n, const dm::float2& uv)
    {
        b.positionData.push_back(p);
        b.normalData.push_back(NormalToSnorm8(n));
        b.texcoord1Data.push_back(uv);
    }

    static void PrimQuad(engine::BufferGroup& b, const dm::float3& a, const dm::float3& c1, const dm::float3& c2, const dm::float3& d, const dm::float3& n)
    {
        const uint32_t base = uint32_t(b.positionData.size());
        PrimVertex(b, a, n, dm::float2(0.f, 0.f));
        PrimVertex(b, c1, n, dm::float2(1.f, 0.f));
        PrimVertex(b, c2, n, dm::float2(1.f, 1.f));
        PrimVertex(b, d, n, dm::float2(0.f, 1.f));
        b.indexData.insert(b.indexData.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
    }

    static void GeneratePrimitiveMesh(int type, engine::BufferGroup& b, dm::box3& bounds)
    {
        const float PI = dm::PI_f;
        bounds = dm::box3(dm::float3(-0.5f), dm::float3(0.5f));

        if (type == 0)
        {
            const float s = 0.5f;
            PrimQuad(b, { -s, -s,  s }, {  s, -s,  s }, {  s,  s,  s }, { -s,  s,  s }, { 0, 0, 1 });
            PrimQuad(b, {  s, -s, -s }, { -s, -s, -s }, { -s,  s, -s }, {  s,  s, -s }, { 0, 0, -1 });
            PrimQuad(b, {  s, -s,  s }, {  s, -s, -s }, {  s,  s, -s }, {  s,  s,  s }, { 1, 0, 0 });
            PrimQuad(b, { -s, -s, -s }, { -s, -s,  s }, { -s,  s,  s }, { -s,  s, -s }, { -1, 0, 0 });
            PrimQuad(b, { -s,  s,  s }, {  s,  s,  s }, {  s,  s, -s }, { -s,  s, -s }, { 0, 1, 0 });
            PrimQuad(b, { -s, -s, -s }, {  s, -s, -s }, {  s, -s,  s }, { -s, -s,  s }, { 0, -1, 0 });
        }
        else if (type == 1)
        {
            const uint32_t sides = 32, slices = 20;
            for (uint32_t y = 0; y <= slices; y++)
            {
                const float v = float(y) / float(slices);
                const float phi = v * PI;
                for (uint32_t x = 0; x <= sides; x++)
                {
                    const float u = float(x) / float(sides);
                    const float theta = u * 2.f * PI;
                    const dm::float3 n(std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta));
                    PrimVertex(b, n * 0.5f, n, dm::float2(u, v));
                }
            }
            for (uint32_t y = 0; y < slices; y++)
                for (uint32_t x = 0; x < sides; x++)
                {
                    const uint32_t i0 = y * (sides + 1) + x;
                    const uint32_t i1 = i0 + 1;
                    const uint32_t i2 = i0 + (sides + 1);
                    const uint32_t i3 = i2 + 1;
                    b.indexData.insert(b.indexData.end(), { i0, i2, i1, i1, i2, i3 });
                }
        }
        else if (type == 2)
        {
            PrimQuad(b, { -0.5f, 0.f,  0.5f }, { 0.5f, 0.f,  0.5f }, { 0.5f, 0.f, -0.5f }, { -0.5f, 0.f, -0.5f }, { 0, 1, 0 });
            bounds = dm::box3(dm::float3(-0.5f, -0.01f, -0.5f), dm::float3(0.5f, 0.01f, 0.5f));
        }
        else if (type == 3 || type == 4)
        {
            const bool cone = (type == 4);
            const uint32_t sides = 32;
            const float r = 0.5f, h = 0.5f;
            for (uint32_t i = 0; i < sides; i++)
            {
                const float a0 = 2.f * PI * float(i) / float(sides);
                const float a1 = 2.f * PI * float(i + 1) / float(sides);
                const float u0 = float(i) / float(sides), u1 = float(i + 1) / float(sides);
                const dm::float3 n0(std::cos(a0), 0.f, std::sin(a0));
                const dm::float3 n1(std::cos(a1), 0.f, std::sin(a1));
                const uint32_t base = uint32_t(b.positionData.size());
                if (cone)
                {
                    dm::float3 sn0 = dm::normalize(dm::float3(n0.x, r / (2.f * h), n0.z));
                    dm::float3 sn1 = dm::normalize(dm::float3(n1.x, r / (2.f * h), n1.z));
                    PrimVertex(b, { n0.x * r, -h, n0.z * r }, sn0, dm::float2(u0, 0.f));
                    PrimVertex(b, { n1.x * r, -h, n1.z * r }, sn1, dm::float2(u1, 0.f));
                    PrimVertex(b, { 0.f, h, 0.f }, dm::normalize(sn0 + sn1), dm::float2((u0 + u1) * 0.5f, 1.f));
                    b.indexData.insert(b.indexData.end(), { base, base + 1, base + 2 });
                }
                else
                {
                    PrimVertex(b, { n0.x * r, -h, n0.z * r }, n0, dm::float2(u0, 0.f));
                    PrimVertex(b, { n1.x * r, -h, n1.z * r }, n1, dm::float2(u1, 0.f));
                    PrimVertex(b, { n1.x * r,  h, n1.z * r }, n1, dm::float2(u1, 1.f));
                    PrimVertex(b, { n0.x * r,  h, n0.z * r }, n0, dm::float2(u0, 1.f));
                    b.indexData.insert(b.indexData.end(), { base, base + 1, base + 2, base, base + 2, base + 3 });
                }
            }
            const float capY = -h;
            const dm::float3 capN(0.f, -1.f, 0.f);
            const uint32_t center = uint32_t(b.positionData.size());
            PrimVertex(b, { 0.f, capY, 0.f }, capN, dm::float2(0.5f, 0.5f));
            for (uint32_t i = 0; i <= sides; i++)
            {
                const float a = 2.f * PI * float(i) / float(sides);
                PrimVertex(b, { std::cos(a) * r, capY, std::sin(a) * r }, capN, dm::float2(std::cos(a) * 0.5f + 0.5f, std::sin(a) * 0.5f + 0.5f));
            }
            for (uint32_t i = 0; i < sides; i++)
                b.indexData.insert(b.indexData.end(), { center, center + 1 + i + 1, center + 1 + i });
            if (!cone)
            {
                const uint32_t topCenter = uint32_t(b.positionData.size());
                const dm::float3 topN(0.f, 1.f, 0.f);
                PrimVertex(b, { 0.f, h, 0.f }, topN, dm::float2(0.5f, 0.5f));
                for (uint32_t i = 0; i <= sides; i++)
                {
                    const float a = 2.f * PI * float(i) / float(sides);
                    PrimVertex(b, { std::cos(a) * r, h, std::sin(a) * r }, topN, dm::float2(std::cos(a) * 0.5f + 0.5f, std::sin(a) * 0.5f + 0.5f));
                }
                for (uint32_t i = 0; i < sides; i++)
                    b.indexData.insert(b.indexData.end(), { topCenter, topCenter + 1 + i, topCenter + 1 + i + 1 });
            }
        }
    }

public:

    bool m_UpdateWindowTitle = true;

    void SetCameraLookAt(const dm::float3& pos, const dm::float3& target)
    {
        m_Camera.LookAt(pos, target);
    }

    void SetCameraRotateMouseButton(int glfwButton) { m_Camera.SetRotateMouseButton(glfwButton); }

    dm::float3 GetCameraPosition() const { return m_Camera.GetPosition(); }
    dm::float3 GetCameraTarget() const { return m_Camera.GetPosition() + m_Camera.GetDir(); }
    const dm::affine3& GetCameraWorldToView() const { return m_Camera.GetWorldToViewMatrix(); }

    dm::float3 GetSceneCenter() const
    {
        if (m_Scene && m_Scene->GetSceneGraph() && m_Scene->GetSceneGraph()->GetRootNode())
            return m_Scene->GetSceneGraph()->GetRootNode()->GetGlobalBoundingBox().center();
        return dm::float3(0.f);
    }

    static bool RayAabb(const dm::float3& ro, const dm::float3& rd, const dm::float3& center, const dm::float3& half, float& tHit)
    {
        float tmin = 0.f, tmax = 1e30f;
        for (int i = 0; i < 3; i++)
        {
            if (std::abs(rd[i]) < 1e-8f)
            {
                if (ro[i] < center[i] - half[i] || ro[i] > center[i] + half[i])
                    return false;
            }
            else
            {
                const float inv = 1.f / rd[i];
                float t1 = (center[i] - half[i] - ro[i]) * inv;
                float t2 = (center[i] + half[i] - ro[i]) * inv;
                if (t1 > t2)
                    std::swap(t1, t2);
                tmin = std::max(tmin, t1);
                tmax = std::min(tmax, t2);
                if (tmin > tmax)
                    return false;
            }
        }
        tHit = tmin;
        return true;
    }

    std::string PickModelName(const dm::float3& ro, const dm::float3& rd) const
    {
        if (!m_Scene || !m_Scene->GetSceneGraph())
            return std::string();
        float bestT = 1e30f;
        std::string bestName;
        for (const auto& instance : m_Scene->GetSceneGraph()->GetMeshInstances())
        {
            engine::SceneGraphNode* node = instance->GetNode();
            if (!node)
                continue;
            const dm::box3& bb = node->GetGlobalBoundingBox();
            if (bb.isempty())
                continue;
            float t;
            if (!RayAabb(ro, rd, bb.center(), bb.diagonal() * 0.5f, t) || t >= bestT)
                continue;
            bestT = t;
            engine::SceneGraphNode* top = node;
            while (top->GetParent() && top->GetParent()->GetParent())
                top = top->GetParent();
            bestName = top->GetName();
        }
        return bestName;
    }

    void GamepadUpdate(float lx, float ly, float rx, float ry, float ud, float sp, float dt)
    {
        m_Camera.GamepadUpdate(lx, ly, rx, ry, ud, sp, dt);
    }

    struct MaterialSummary
    {
        std::string name;
        float roughness = 0.f;
        float metalness = 0.f;
        dm::float3 baseColor = dm::float3(1.f);
        std::string texture;
        nvrhi::TextureHandle baseTexture;
        std::vector<std::string> slots;
        std::string normalTexture;
        std::string ormTexture;
    };

    std::vector<MaterialSummary> GetModelMaterials(const std::string& modelName) const
    {
        std::vector<MaterialSummary> out;
        if (!m_Scene || !m_EcsStage)
            return out;
        const std::filesystem::path rootDir = app::GetDirectoryWithExecutable().parent_path();
        bool matchesLoaded = false;
        for (ecs::Prim prim : m_EcsStage->GetPrims())
        {
            if (prim.HasAttribute<ecs::NameAttribute>() && prim.GetAttribute<ecs::NameAttribute>().value == modelName &&
                prim.HasAttribute<ecs::ModelAttribute>())
            {
                const std::filesystem::path p = rootDir / prim.GetAttribute<ecs::ModelAttribute>().path;
                if (p.lexically_normal() == m_CurrentModelPath.lexically_normal())
                    matchesLoaded = true;
                break;
            }
        }
        if (!matchesLoaded)
            return out;
        std::vector<const engine::Material*> seen;
        for (const auto& instance : m_Scene->GetSceneGraph()->GetMeshInstances())
        {
            for (const auto& geo : instance->GetMesh()->geometries)
            {
                const engine::Material* mat = geo->material.get();
                if (!mat)
                    continue;
                if (std::find(seen.begin(), seen.end(), mat) != seen.end())
                    continue;
                seen.push_back(mat);
                MaterialSummary s;
                s.name = mat->name;
                s.roughness = mat->roughness;
                s.metalness = mat->metalness;
                s.baseColor = mat->baseOrDiffuseColor;
                s.texture = mat->baseOrDiffuseTexture ? mat->baseOrDiffuseTexture->path : std::string();
                s.baseTexture = mat->baseOrDiffuseTexture ? mat->baseOrDiffuseTexture->texture : nullptr;
                if (mat->baseOrDiffuseTexture) s.slots.push_back("Base");
                if (mat->metalRoughOrSpecularTexture) s.slots.push_back(mat->useSpecularGlossModel ? "SpecGloss" : "ORM");
                if (mat->normalTexture) s.slots.push_back("Normal");
                if (mat->emissiveTexture) s.slots.push_back("Emissive");
                if (mat->occlusionTexture) s.slots.push_back("Occlusion");
                if (mat->opacityTexture) s.slots.push_back("Opacity");
                if (mat->transmissionTexture) s.slots.push_back("Transmission");
                s.normalTexture = mat->normalTexture ? mat->normalTexture->path : std::string();
                s.ormTexture = mat->metalRoughOrSpecularTexture ? mat->metalRoughOrSpecularTexture->path : std::string();
                out.push_back(s);
            }
        }
        return out;
    }

    void ApplyMaterialGraph(const std::string& materialName, const donut::engine::MaterialGraph& g)
    {
        if (!m_Scene)
            return;
        const donut::engine::MatPBR p = donut::engine::EvaluatePBR(g);
        const std::filesystem::path rootDir = app::GetDirectoryWithExecutable().parent_path();
        nvrhi::CommandListHandle cmd = GetDevice()->createCommandList();
        cmd->open();
        for (const auto& instance : m_Scene->GetSceneGraph()->GetMeshInstances())
        {
            for (const auto& geo : instance->GetMesh()->geometries)
            {
                const auto& mat = geo->material;
                if (!mat || mat->name != materialName)
                    continue;
                mat->roughness = p.roughness;
                mat->metalness = p.metalness;
                if (p.baseColor.tex && !p.baseColor.texture.empty())
                {
                    mat->baseOrDiffuseTexture = m_TextureCache->LoadTextureFromFile(rootDir / p.baseColor.texture, true, m_CommonPasses.get(), cmd);
                    mat->enableBaseOrDiffuseTexture = true;
                }
                else
                {
                    mat->baseOrDiffuseColor = dm::float3(p.baseColor.color.x, p.baseColor.color.y, p.baseColor.color.z);
                    mat->baseOrDiffuseTexture = nullptr;
                    mat->enableBaseOrDiffuseTexture = false;
                }
                if (p.normal.tex && !p.normal.texture.empty())
                    mat->normalTexture = m_TextureCache->LoadTextureFromFile(rootDir / p.normal.texture, true, m_CommonPasses.get(), cmd);
                if (p.emissive.tex && !p.emissive.texture.empty())
                    mat->emissiveTexture = m_TextureCache->LoadTextureFromFile(rootDir / p.emissive.texture, true, m_CommonPasses.get(), cmd);
                else
                    mat->emissiveColor = dm::float3(p.emissive.color.x, p.emissive.color.y, p.emissive.color.z);
                mat->dirty = true;
            }
        }
        m_Scene->RefreshBuffers(cmd, GetFrameIndex());
        cmd->close();
        GetDevice()->executeCommandList(cmd);
    }

    void SetModelVisible(const std::string& name, bool visible)
    {
        if (visible)
            m_HiddenModels.erase(name);
        else
            m_HiddenModels.insert(name);
    }
    void SetMainVisible(bool v) { SetModelVisible("IntelSponza", v); }
    void SetCurtainsVisible(bool v) { SetModelVisible("Curtains", v); }
    void SetSunEnabled(bool v) { m_SunEnabled = v; }
    void SetSkyEnabled(bool v) { m_SkyEnabled = v; }

    void FrameCamera()
    {
        if (!m_Scene)
            return;
        const dm::box3 bounds = m_Scene->GetSceneGraph()->GetRootNode()->GetGlobalBoundingBox();
        if (bounds.isempty())
            return;
        const dm::float3 center = bounds.center();
        const dm::float3 size = bounds.m_maxs - bounds.m_mins;
        const float radius = std::max(size.x, std::max(size.y, size.z));
        m_Camera.LookAt(center + dm::float3(0.f, radius * 0.35f, -radius * 0.9f), center);
        m_Camera.SetMoveSpeed(radius * 0.3f);
    }

    ~BindlessRayTracing() override
    {
        RemoveUIRenderPass();
    }

    void AddUIRenderPass()
    {
        if (m_StageUI && !m_StageUIAdded)
        {
            GetDeviceManager()->AddRenderPassToBack(m_StageUI.get());
            m_StageUIAdded = true;
        }
    }

    void RemoveUIRenderPass()
    {
        if (m_StageUI && m_StageUIAdded)
        {
            GetDeviceManager()->RemoveRenderPass(m_StageUI.get());
            m_StageUIAdded = false;
        }
    }

    bool Init(bool useRayQuery, const std::filesystem::path& sceneFileName, const std::filesystem::path& stageFileName, bool createStageUI = true)
    {
        std::filesystem::path frameworkShaderPath = app::GetDirectoryWithExecutable() / "shaders/framework" / app::GetShaderTypeName(GetDevice()->getGraphicsAPI());
        std::filesystem::path appShaderPath = app::GetDirectoryWithExecutable() / "shaders/rt_bindless" / app::GetShaderTypeName(GetDevice()->getGraphicsAPI());
        
		m_RootFS = std::make_shared<vfs::RootFileSystem>();
		m_RootFS->mount("/shaders/donut", frameworkShaderPath);
		m_RootFS->mount("/shaders/app", appShaderPath);

		m_ShaderFactory = std::make_shared<engine::ShaderFactory>(GetDevice(), m_RootFS, "/shaders");
		m_CommonPasses = std::make_shared<engine::CommonRenderPasses>(GetDevice(), m_ShaderFactory);
        m_BindingCache = std::make_unique<engine::BindingCache>(GetDevice());

        std::filesystem::path fsr3ShaderPath = app::GetDirectoryWithExecutable() / "shaders/fsr3" / app::GetShaderTypeName(GetDevice()->getGraphicsAPI());
        m_RootFS->mount("/shaders/fsr3", fsr3ShaderPath);
        m_Fsr3 = std::make_unique<render::Fsr3UpscalerPass>(GetDevice(), *m_ShaderFactory, "fsr3");

        nvrhi::BindingLayoutDesc fsrDepthLayoutDesc;
        fsrDepthLayoutDesc.visibility = nvrhi::ShaderType::Compute;
        fsrDepthLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::Texture_SRV(0),
            nvrhi::BindingLayoutItem::Texture_UAV(0)
        };
        m_FsrDepthLayout = GetDevice()->createBindingLayout(fsrDepthLayoutDesc);
        nvrhi::ShaderHandle fsrDepthShader = m_ShaderFactory->CreateShader("fsr3/fsr_prepare_depth.hlsl", "main", nullptr, nvrhi::ShaderType::Compute);
        if (fsrDepthShader)
        {
            nvrhi::ComputePipelineDesc fsrDepthPipelineDesc;
            fsrDepthPipelineDesc.bindingLayouts = { m_FsrDepthLayout };
            fsrDepthPipelineDesc.CS = fsrDepthShader;
            m_FsrDepthPipeline = GetDevice()->createComputePipeline(fsrDepthPipelineDesc);
        }

#ifdef DONUT_WITH_JOLT
        m_Physics.Init();
#endif

        nvrhi::BindingLayoutDesc compositeLayoutDesc;
        compositeLayoutDesc.visibility = nvrhi::ShaderType::Compute;
        compositeLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(0),
            nvrhi::BindingLayoutItem::Texture_SRV(0),
            nvrhi::BindingLayoutItem::Texture_SRV(1),
            nvrhi::BindingLayoutItem::Texture_SRV(2),
            nvrhi::BindingLayoutItem::Texture_SRV(3),
            nvrhi::BindingLayoutItem::Texture_SRV(4),
            nvrhi::BindingLayoutItem::Texture_SRV(5),
            nvrhi::BindingLayoutItem::Texture_SRV(6),
            nvrhi::BindingLayoutItem::Texture_SRV(7),
            nvrhi::BindingLayoutItem::Texture_UAV(0)
        };
        m_CompositeLayout = GetDevice()->createBindingLayout(compositeLayoutDesc);
        m_CompositeShader = m_ShaderFactory->CreateShader("app/ssao_composite.hlsl", "main", nullptr, nvrhi::ShaderType::Compute);
        if (!m_CompositeShader)
            return false;

        nvrhi::ComputePipelineDesc compositePipelineDesc;
        compositePipelineDesc.bindingLayouts = { m_CompositeLayout };
        compositePipelineDesc.CS = m_CompositeShader;
        m_CompositePipeline = GetDevice()->createComputePipeline(compositePipelineDesc);
        if (!m_CompositePipeline)
            return false;

        m_CompositeCB = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(CompositeConstants), "CompositeConstants", engine::c_MaxRenderPassConstantBufferVersions));

        m_ReprojectCB = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(ShadowDenoiseConstants), "ShadowReprojectConstants", engine::c_MaxRenderPassConstantBufferVersions));

        m_BitpackCB = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(ShadowDenoiseConstants), "ShadowBitpackConstants", engine::c_MaxRenderPassConstantBufferVersions));

        m_TemporalCB = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(ShadowDenoiseConstants), "ShadowTemporalConstants", engine::c_MaxRenderPassConstantBufferVersions));

        for (int i = 0; i < 3; i++)
        {
            m_AtrousCB[i] = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
                sizeof(ShadowDenoiseConstants), "ShadowAtrousConstants", engine::c_MaxRenderPassConstantBufferVersions));
        }

        nvrhi::BindingLayoutDesc reprojectLayoutDesc;
        reprojectLayoutDesc.visibility = nvrhi::ShaderType::Compute;
        reprojectLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(0),
            nvrhi::BindingLayoutItem::Texture_SRV(0),
            nvrhi::BindingLayoutItem::Texture_SRV(1),
            nvrhi::BindingLayoutItem::Texture_SRV(2),
            nvrhi::BindingLayoutItem::Texture_UAV(0),
            nvrhi::BindingLayoutItem::Texture_UAV(1)
        };
        m_ReprojectLayout = GetDevice()->createBindingLayout(reprojectLayoutDesc);
        m_ReprojectShader = m_ShaderFactory->CreateShader("app/shadow_reproject.hlsl", "main", nullptr, nvrhi::ShaderType::Compute);
        if (!m_ReprojectShader)
            return false;

        nvrhi::ComputePipelineDesc reprojectPipelineDesc;
        reprojectPipelineDesc.bindingLayouts = { m_ReprojectLayout };
        reprojectPipelineDesc.CS = m_ReprojectShader;
        m_ReprojectPipeline = GetDevice()->createComputePipeline(reprojectPipelineDesc);
        if (!m_ReprojectPipeline)
            return false;

        nvrhi::BindingLayoutDesc bitpackLayoutDesc;
        bitpackLayoutDesc.visibility = nvrhi::ShaderType::Compute;
        bitpackLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(0),
            nvrhi::BindingLayoutItem::Texture_SRV(0),
            nvrhi::BindingLayoutItem::Texture_UAV(0)
        };
        m_BitpackLayout = GetDevice()->createBindingLayout(bitpackLayoutDesc);
        m_BitpackShader = m_ShaderFactory->CreateShader("app/shadow_bitpack.hlsl", "main", nullptr, nvrhi::ShaderType::Compute);
        if (!m_BitpackShader)
            return false;

        nvrhi::ComputePipelineDesc bitpackPipelineDesc;
        bitpackPipelineDesc.bindingLayouts = { m_BitpackLayout };
        bitpackPipelineDesc.CS = m_BitpackShader;
        m_BitpackPipeline = GetDevice()->createComputePipeline(bitpackPipelineDesc);
        if (!m_BitpackPipeline)
            return false;

        nvrhi::BindingLayoutDesc temporalLayoutDesc;
        temporalLayoutDesc.visibility = nvrhi::ShaderType::Compute;
        temporalLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(0),
            nvrhi::BindingLayoutItem::Texture_SRV(0),
            nvrhi::BindingLayoutItem::Texture_SRV(1),
            nvrhi::BindingLayoutItem::Texture_SRV(2),
            nvrhi::BindingLayoutItem::Texture_SRV(3),
            nvrhi::BindingLayoutItem::Texture_SRV(4),
            nvrhi::BindingLayoutItem::Texture_SRV(5),
            nvrhi::BindingLayoutItem::Texture_SRV(6),
            nvrhi::BindingLayoutItem::Texture_SRV(7),
            nvrhi::BindingLayoutItem::Texture_UAV(0),
            nvrhi::BindingLayoutItem::Texture_UAV(1),
            nvrhi::BindingLayoutItem::Texture_UAV(2),
            nvrhi::BindingLayoutItem::Sampler(0)
        };
        m_TemporalLayout = GetDevice()->createBindingLayout(temporalLayoutDesc);
        m_TemporalShader = m_ShaderFactory->CreateShader("app/shadow_temporal.hlsl", "main", nullptr, nvrhi::ShaderType::Compute);
        if (!m_TemporalShader)
            return false;

        nvrhi::ComputePipelineDesc temporalPipelineDesc;
        temporalPipelineDesc.bindingLayouts = { m_TemporalLayout };
        temporalPipelineDesc.CS = m_TemporalShader;
        m_TemporalPipeline = GetDevice()->createComputePipeline(temporalPipelineDesc);
        if (!m_TemporalPipeline)
            return false;

        m_ShadowBlurCB = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(ShadowDenoiseConstants), "ShadowBlurConstants", engine::c_MaxRenderPassConstantBufferVersions));
        nvrhi::BindingLayoutDesc blurLayoutDesc;
        blurLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::ConstantBuffer(0),
            nvrhi::BindingLayoutItem::Texture_SRV(0),
            nvrhi::BindingLayoutItem::Texture_SRV(1),
            nvrhi::BindingLayoutItem::Texture_SRV(2),
            nvrhi::BindingLayoutItem::Texture_UAV(0)
        };
        m_ShadowBlurLayout = GetDevice()->createBindingLayout(blurLayoutDesc);
        nvrhi::ShaderHandle blurShader = m_ShaderFactory->CreateShader("app/shadow_blur.hlsl", "main", nullptr, nvrhi::ShaderType::Compute);
        if (blurShader)
        {
            nvrhi::ComputePipelineDesc blurPipelineDesc;
            blurPipelineDesc.bindingLayouts = { m_ShadowBlurLayout };
            blurPipelineDesc.CS = blurShader;
            m_ShadowBlurPipeline = GetDevice()->createComputePipeline(blurPipelineDesc);
        }


        nvrhi::BindingLayoutDesc denoiseLayoutDesc;
        denoiseLayoutDesc.visibility = nvrhi::ShaderType::Compute;
        denoiseLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(0),
            nvrhi::BindingLayoutItem::Texture_SRV(0),
            nvrhi::BindingLayoutItem::Texture_SRV(1),
            nvrhi::BindingLayoutItem::Texture_SRV(2),
            nvrhi::BindingLayoutItem::Texture_SRV(3),
            nvrhi::BindingLayoutItem::Texture_UAV(0)
        };
        m_DenoiseLayout = GetDevice()->createBindingLayout(denoiseLayoutDesc);
        m_DenoiseShader = m_ShaderFactory->CreateShader("app/shadow_denoise.hlsl", "main", nullptr, nvrhi::ShaderType::Compute);
        if (!m_DenoiseShader)
            return false;

        nvrhi::ComputePipelineDesc denoisePipelineDesc;
        denoisePipelineDesc.bindingLayouts = { m_DenoiseLayout };
        denoisePipelineDesc.CS = m_DenoiseShader;
        m_DenoisePipeline = GetDevice()->createComputePipeline(denoisePipelineDesc);
        if (!m_DenoisePipeline)
            return false;

        nvrhi::BindlessLayoutDesc bindlessLayoutDesc;
        bindlessLayoutDesc.visibility = nvrhi::ShaderType::All;
        bindlessLayoutDesc.firstSlot = 0;
        bindlessLayoutDesc.maxCapacity = 1024;
        bindlessLayoutDesc.registerSpaces = {
            nvrhi::BindingLayoutItem::RawBuffer_SRV(1),
            nvrhi::BindingLayoutItem::Texture_SRV(2)
        };
        m_BindlessLayout = GetDevice()->createBindlessLayout(bindlessLayoutDesc);

        nvrhi::BindingLayoutDesc globalBindingLayoutDesc;
        globalBindingLayoutDesc.visibility = nvrhi::ShaderType::All;
        globalBindingLayoutDesc.bindings = {
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(0),
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(1),
            nvrhi::BindingLayoutItem::VolatileConstantBuffer(2),
            nvrhi::BindingLayoutItem::RayTracingAccelStruct(0),
            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(1),
            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(2),
            nvrhi::BindingLayoutItem::StructuredBuffer_SRV(3),
            nvrhi::BindingLayoutItem::Sampler(0),
            nvrhi::BindingLayoutItem::Texture_UAV(0),
            nvrhi::BindingLayoutItem::Texture_UAV(1),
            nvrhi::BindingLayoutItem::Texture_UAV(2),
            nvrhi::BindingLayoutItem::Texture_UAV(3),
            nvrhi::BindingLayoutItem::Texture_UAV(4),
            nvrhi::BindingLayoutItem::Texture_UAV(5),
            nvrhi::BindingLayoutItem::Texture_UAV(6),
            nvrhi::BindingLayoutItem::Texture_UAV(7),
            nvrhi::BindingLayoutItem::Texture_UAV(8),
            nvrhi::BindingLayoutItem::Texture_UAV(9),
            nvrhi::BindingLayoutItem::Texture_UAV(10),
            nvrhi::BindingLayoutItem::Texture_UAV(11)
        };
        m_BindingLayout = GetDevice()->createBindingLayout(globalBindingLayoutDesc);

        m_DescriptorTable = std::make_shared<engine::DescriptorTableManager>(GetDevice(), m_BindlessLayout);

        auto nativeFS = std::make_shared<vfs::NativeFileSystem>();
        m_TextureCache = std::make_shared<engine::TextureCache>(GetDevice(), nativeFS, m_DescriptorTable);
        m_TextureCache->SetMaxTextureSize(2048);
        
        SetAsynchronousLoadingEnabled(false);
        BeginLoadingScene(nativeFS, sceneFileName);
        m_CurrentModelPath = sceneFileName;

        m_SunLight = std::make_shared<engine::DirectionalLight>();
        m_Scene->GetSceneGraph()->AttachLeafNode(m_Scene->GetSceneGraph()->GetRootNode(), m_SunLight);

        m_SunLight->SetDirection(double3(0.1f, -1.0f, -0.15f));
        m_SunLight->angularSize = 0.53f;
        m_SunLight->irradiance = 4.f;

        m_SkyParams.brightness = 0.12f;

        m_Scene->FinishedLoading(GetFrameIndex());
        
        m_Camera.LookAt(float3(0.f, 1.8f, 0.f), float3(1.f, 1.8f, 0.f));
        m_Camera.SetMoveSpeed(3.f);

        m_ConstantBuffer = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(LightingConstants), "LightingConstants", engine::c_MaxRenderPassConstantBufferVersions));

        m_SkyCB = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(ProceduralSkyShaderParameters), "SkyConstants", engine::c_MaxRenderPassConstantBufferVersions));

        m_FrameCB = GetDevice()->createBuffer(nvrhi::utils::CreateVolatileConstantBufferDesc(
            sizeof(FrameConstants), "FrameConstants", engine::c_MaxRenderPassConstantBufferVersions));

        if (useRayQuery)
        {
            if (!CreateComputePipeline(*m_ShaderFactory))
                return false;
        }
        else
        {
            if (!CreateRayTracingPipeline(*m_ShaderFactory))
                return false;
        }

        m_CommandList = GetDevice()->createCommandList();

        m_CommandList->open();

        CreateAccelStructs(m_CommandList);

        m_CommandList->close();
        GetDevice()->executeCommandList(m_CommandList);

        GetDevice()->waitForIdle();

        if (!stageFileName.empty())
        {
            m_EcsStage = std::make_unique<ecs::Stage>();
            if (!m_EcsStage->Load(stageFileName))
                log::warning("Failed to load stage '%s'", stageFileName.generic_string().c_str());

            if (createStageUI)
            {
                m_StageUI = std::make_shared<StagePanelUI>(GetDeviceManager(), *m_EcsStage);
                if (!m_StageUI->Init(m_ShaderFactory))
                {
                    m_StageUI.reset();
                    return false;
                }
                m_StageUI->SetStageFile(stageFileName);
            }
        }

        return true;
    }

    bool LoadScene(std::shared_ptr<vfs::IFileSystem> fs, const std::filesystem::path& sceneFileName) override 
    {
        std::unique_ptr<engine::Scene> scene = std::make_unique<engine::Scene>(GetDevice(),
            *m_ShaderFactory, fs, m_TextureCache, m_DescriptorTable, nullptr);

        if (sceneFileName.empty())
        {
            scene->CreateSceneGraph();
            auto root = std::make_shared<engine::SceneGraphNode>();
            root->SetName("SceneRoot");
            scene->GetSceneGraph()->SetRootNode(root);
            m_Scene = std::move(scene);
            return true;
        }

        if (scene->Load(sceneFileName))
        {
            m_Scene = std::move(scene);
            return true;
        }

        return false;
    }

    bool KeyboardUpdate(int key, int scancode, int action, int mods) override
    {
        m_Camera.KeyboardUpdate(key, scancode, action, mods);

        if (key == GLFW_KEY_SPACE && action == GLFW_PRESS)
        {
            m_EnableAnimations = !m_EnableAnimations;
            return true;
        }

        if (key == GLFW_KEY_F5 && action == GLFW_PRESS)
        {
            if (m_StageUI)
                m_StageUI->ReloadStage();
            return true;
        }

        return true;
    }

    bool MousePosUpdate(double xpos, double ypos) override
    {
        m_Camera.MousePosUpdate(xpos, ypos);
        return true;
    }

    bool MouseButtonUpdate(int button, int action, int mods) override
    {
        m_Camera.MouseButtonUpdate(button, action, mods);
        return true;
    }

    bool MouseScrollUpdate(double xoffset, double yoffset) override
    {
        m_Camera.MouseScrollUpdate(xoffset, yoffset);
        return true;
    }

    void Animate(float fElapsedTimeSeconds) override
    {
        m_Camera.Animate(fElapsedTimeSeconds);

        if (m_ToneMappingPass)
            m_ToneMappingPass->AdvanceFrame(fElapsedTimeSeconds);

        if (IsSceneLoaded() && m_EnableAnimations)
        {
            m_WallclockTime += fElapsedTimeSeconds;
            float offset = 0;

            for (const auto& anim : m_Scene->GetSceneGraph()->GetAnimations())
            {
                float duration = anim->GetDuration();
                float integral;
                float animationTime = std::modf((m_WallclockTime + offset) / duration, &integral) * duration;
                (void)anim->Apply(animationTime);
                offset += 1.0f;
            }
        }

        const char* extraInfo = (m_RayPipeline != nullptr) ? "- using RayPipeline" : "- using RayQuery";
        if (m_UpdateWindowTitle)
            GetDeviceManager()->SetInformativeWindowTitle(g_WindowTitle, extraInfo);
    }

    bool CreateRayTracingPipeline(engine::ShaderFactory& shaderFactory)
    {
        std::vector<engine::ShaderMacro> defines = { { "USE_RAY_QUERY", "0" } };
        m_ShaderLibrary = shaderFactory.CreateShaderLibrary("app/rt_bindless.hlsl", &defines);

        if (!m_ShaderLibrary)
            return false;

        nvrhi::rt::PipelineDesc pipelineDesc;
        pipelineDesc.globalBindingLayouts = { m_BindingLayout, m_BindlessLayout };
        pipelineDesc.shaders = {
            { "", m_ShaderLibrary->getShader("RayGen", nvrhi::ShaderType::RayGeneration), nullptr },
            { "", m_ShaderLibrary->getShader("Miss", nvrhi::ShaderType::Miss), nullptr }
        };

        pipelineDesc.hitGroups = { {
            "HitGroup",
            m_ShaderLibrary->getShader("ClosestHit", nvrhi::ShaderType::ClosestHit),
            m_ShaderLibrary->getShader("AnyHit", nvrhi::ShaderType::AnyHit),
            nullptr, // intersectionShader
            nullptr, // bindingLayout
            false  // isProceduralPrimitive
        } };

        pipelineDesc.maxPayloadSize = sizeof(float) * 6;

        m_RayPipeline = GetDevice()->createRayTracingPipeline(pipelineDesc);

        if (!m_RayPipeline)
            return false;

        auto shaderTableDesc = nvrhi::rt::ShaderTableDesc()
            .enableCaching(3)
            .setDebugName("Shader Table");
        m_ShaderTable = m_RayPipeline->createShaderTable(shaderTableDesc);

        if (!m_ShaderTable)
            return false;

        m_ShaderTable->setRayGenerationShader("RayGen");
        m_ShaderTable->addHitGroup("HitGroup");
        m_ShaderTable->addMissShader("Miss");

        return true;
    }

    bool CreateComputePipeline(engine::ShaderFactory& shaderFactory)
    {
        std::vector<engine::ShaderMacro> defines = { { "USE_RAY_QUERY", "1" } };
        m_ComputeShader = shaderFactory.CreateShader("app/rt_bindless.hlsl", "main", &defines, nvrhi::ShaderType::Compute);

        if (!m_ComputeShader)
            return false;

        auto pipelineDesc = nvrhi::ComputePipelineDesc()
            .setComputeShader(m_ComputeShader)
            .addBindingLayout(m_BindingLayout)
            .addBindingLayout(m_BindlessLayout);

        m_ComputePipeline = GetDevice()->createComputePipeline(pipelineDesc);

        if (!m_ComputePipeline)
            return false;

        return true;
    }

    void GetMeshBlasDesc(engine::MeshInfo& mesh, nvrhi::rt::AccelStructDesc& blasDesc) const
    {
        blasDesc.isTopLevel = false;
        blasDesc.debugName = mesh.name;

        for (const auto& geometry : mesh.geometries)
        {
            nvrhi::rt::GeometryDesc geometryDesc;
            auto & triangles = geometryDesc.geometryData.triangles;
            triangles.indexBuffer = mesh.buffers->indexBuffer;
            triangles.indexOffset = (mesh.indexOffset + geometry->indexOffsetInMesh) * sizeof(uint32_t);
            triangles.indexFormat = nvrhi::Format::R32_UINT;
            triangles.indexCount = geometry->numIndices;
            triangles.vertexBuffer = mesh.buffers->vertexBuffer;
            triangles.vertexOffset = (mesh.vertexOffset + geometry->vertexOffsetInMesh) * sizeof(float3) + mesh.buffers->getVertexBufferRange(engine::VertexAttribute::Position).byteOffset;
            triangles.vertexFormat = nvrhi::Format::RGB32_FLOAT;
            triangles.vertexStride = sizeof(float3);
            triangles.vertexCount = geometry->numVertices;
            geometryDesc.geometryType = nvrhi::rt::GeometryType::Triangles;
            bool nonOpaque =
                geometry->material->domain == engine::MaterialDomain::AlphaTested ||
                geometry->material->domain == engine::MaterialDomain::AlphaBlended ||
                geometry->material->domain == engine::MaterialDomain::TransmissiveAlphaTested ||
                geometry->material->domain == engine::MaterialDomain::TransmissiveAlphaBlended;
            geometryDesc.flags = nonOpaque
                ? nvrhi::rt::GeometryFlags::None
                : nvrhi::rt::GeometryFlags::Opaque;
            blasDesc.bottomLevelGeometries.push_back(geometryDesc);
        }

        // don't compact acceleration structures that are built per frame
        if (mesh.skinPrototype != nullptr)
        {
            blasDesc.buildFlags = nvrhi::rt::AccelStructBuildFlags::PreferFastTrace;
        }
        else
        {
            blasDesc.buildFlags = nvrhi::rt::AccelStructBuildFlags::PreferFastTrace | nvrhi::rt::AccelStructBuildFlags::AllowCompaction;
        }
    }

    void CreateAccelStructs(nvrhi::ICommandList* commandList)
    {
        for (const auto& mesh : m_Scene->GetSceneGraph()->GetMeshes())
        {
            if (mesh->isSkinPrototype)
                continue; // skip the skinning prototypes
            
            nvrhi::rt::AccelStructDesc blasDesc;

            GetMeshBlasDesc(*mesh, blasDesc);

            nvrhi::rt::AccelStructHandle as = GetDevice()->createAccelStruct(blasDesc);

            if (!mesh->skinPrototype)
                nvrhi::utils::BuildBottomLevelAccelStruct(commandList, as, blasDesc);

            mesh->accelStruct = as;
        }


        nvrhi::rt::AccelStructDesc tlasDesc;
        tlasDesc.isTopLevel = true;
        tlasDesc.topLevelMaxInstances = m_Scene->GetSceneGraph()->GetMeshInstances().size() + 1024;
        m_TopLevelAS = GetDevice()->createAccelStruct(tlasDesc);
    }

    void BuildTLAS(nvrhi::ICommandList* commandList, uint32_t frameIndex) const
    {
        commandList->beginMarker("Skinned BLAS Updates");

        // Transition all the buffers to their necessary states before building the BLAS'es to allow BLAS batching
        for (const auto& skinnedInstance : m_Scene->GetSceneGraph()->GetSkinnedMeshInstances())
        {
            if (skinnedInstance->GetLastUpdateFrameIndex() < frameIndex)
                continue;

            commandList->setAccelStructState(skinnedInstance->GetMesh()->accelStruct, nvrhi::ResourceStates::AccelStructWrite);
            commandList->setBufferState(skinnedInstance->GetMesh()->buffers->vertexBuffer, nvrhi::ResourceStates::AccelStructBuildInput);
        }
        commandList->commitBarriers();

        // Now build the BLAS'es
        for (const auto& skinnedInstance : m_Scene->GetSceneGraph()->GetSkinnedMeshInstances())
        {
            if (skinnedInstance->GetLastUpdateFrameIndex() < frameIndex)
                continue;
            
            nvrhi::rt::AccelStructDesc blasDesc;
            GetMeshBlasDesc(*skinnedInstance->GetMesh(), blasDesc);
            
            nvrhi::utils::BuildBottomLevelAccelStruct(commandList, skinnedInstance->GetMesh()->accelStruct, blasDesc);
        }
        commandList->endMarker();

        std::vector<nvrhi::rt::InstanceDesc> instances;

        for (const auto& instance : m_Scene->GetSceneGraph()->GetMeshInstances())
        {
            auto* topNode = instance->GetNode();
            while (topNode->GetParent() && topNode->GetParent()->GetParent())
                topNode = topNode->GetParent();
            const std::string modelName = topNode->GetName();
            if (m_HiddenModels.count(modelName))
                continue;
            nvrhi::rt::InstanceDesc instanceDesc;
            instanceDesc.bottomLevelAS = instance->GetMesh()->accelStruct;
            assert(instanceDesc.bottomLevelAS);
            instanceDesc.instanceMask = 1;
            instanceDesc.instanceID = instance->GetInstanceIndex();

            auto node = instance->GetNode();
            assert(node);
            dm::affineToColumnMajor(node->GetLocalToWorldTransformFloat(), instanceDesc.transform);

            instances.push_back(instanceDesc);
        }

        // Compact acceleration structures that are tagged for compaction and have finished executing the original build
        commandList->compactBottomLevelAccelStructs();

        commandList->beginMarker("TLAS Update");
        commandList->buildTopLevelAccelStruct(m_TopLevelAS, instances.data(), instances.size());
        commandList->endMarker();
    }


    void BackBufferResizing() override
    { 
        m_ColorBuffer = nullptr;
        m_LdrColor = nullptr;
        m_GBufferDepth = nullptr;
        m_GBufferNormal = nullptr;
        m_AmbientOcclusion = nullptr;
        m_DirectBuffer = nullptr;
        m_VisBuffer = nullptr;
        m_GeomNormal = nullptr;
        m_NrdNormalRoughness = nullptr;
        m_NrdPenumbra = nullptr;
        m_NrdShadow = nullptr;
        m_NrdTranslucency = nullptr;
        m_ShadowBlurred = nullptr;
        m_ShadowBlurBindingSet = nullptr;
        m_CompositeCustomBindingSet = nullptr;
        m_CompositeRawBindingSet = nullptr;
        m_NrdMV = nullptr;
        m_ReblurSpecIn = nullptr;
        m_ReblurSpecOut = nullptr;
        m_SpecFactor = nullptr;
        m_Nrd.Destroy();
        m_ReprojMap = nullptr;
        m_ShadowMask = nullptr;
        m_TileMeta = nullptr;
        for (int i = 0; i < 3; i++)
            m_DenoiseBuffer[i] = nullptr;
        m_SsaoPass.reset();
        m_ReprojectBindingSet[0] = nullptr;
        m_ReprojectBindingSet[1] = nullptr;
        m_BitpackBindingSet = nullptr;
        m_TemporalBindingSet[0] = nullptr;
        m_TemporalBindingSet[1] = nullptr;
        for (int i = 0; i < 3; i++)
            m_DenoiseBindingSet[i] = nullptr;
        m_CompositeBindingSet = nullptr;
        m_CompositeNoDenoiseBindingSet = nullptr;
        m_CompositeNrdBindingSet = nullptr;
        for (int i = 0; i < 2; i++)
        {
            m_DepthHistory[i] = nullptr;
            m_Moments[i] = nullptr;
        }
        m_BindingSet = nullptr;
        m_HistoryIndex = 0;
        m_HasPrevViewProj = false;
        m_HdrFramebuffer.reset();
        m_LdrFramebuffer.reset();
        m_BloomPass.reset();
        m_ToneMappingPass.reset();
        m_Cmaa2.reset();
        m_RasterColor = nullptr;
        m_RasterDepth = nullptr;
        m_RasterFramebuffer.reset();
        m_RasterSkyPass.reset();
        m_ForwardPass.reset();
        m_FsrHdrOutput = nullptr;
        m_FsrDeviceDepth = nullptr;
        m_FsrHdrFramebuffer.reset();
        m_FsrJitterIndex = 0;
        m_FsrJitter = dm::float2(0.f);
        m_FsrPrevJitter = dm::float2(0.f);
        m_BindingCache->Clear();
    }

    void Render(nvrhi::IFramebuffer* framebuffer) override
    {
        const auto& fbinfo = framebuffer->getFramebufferInfo();

        const bool fsrEnabled = m_EnableFsr && m_Fsr3;
        const float fsrScale = fsrEnabled ? std::clamp(m_FsrRenderScale, 0.25f, 1.f) : 1.f;
        const uint32_t renderWidth = std::max(1u, uint32_t(float(fbinfo.width) * fsrScale));
        const uint32_t renderHeight = std::max(1u, uint32_t(float(fbinfo.height) * fsrScale));

        if (!m_ColorBuffer)
        {
            nvrhi::TextureDesc desc;
            desc.width = renderWidth;
            desc.height = renderHeight;
            desc.isUAV = true;
            desc.isRenderTarget = true;
            desc.keepInitialState = true;
            desc.format = nvrhi::Format::RGBA16_FLOAT;
            desc.initialState = nvrhi::ResourceStates::UnorderedAccess;
            desc.debugName = "ColorBuffer";
            m_ColorBuffer = GetDevice()->createTexture(desc);

            nvrhi::TextureDesc ldrDesc = desc;
            ldrDesc.width = fbinfo.width;
            ldrDesc.height = fbinfo.height;
            ldrDesc.format = nvrhi::Format::SRGBA8_UNORM;
            ldrDesc.isUAV = false;
            ldrDesc.initialState = nvrhi::ResourceStates::RenderTarget;
            ldrDesc.debugName = "LdrColor";
            m_LdrColor = GetDevice()->createTexture(ldrDesc);

            m_HdrFramebuffer = std::make_shared<engine::FramebufferFactory>(GetDevice());
            m_HdrFramebuffer->RenderTargets = { m_ColorBuffer };

            m_LdrFramebuffer = std::make_shared<engine::FramebufferFactory>(GetDevice());
            m_LdrFramebuffer->RenderTargets = { m_LdrColor };

            nvrhi::TextureDesc gbufferDesc = desc;
            gbufferDesc.isRenderTarget = false;
            gbufferDesc.isUAV = true;
            gbufferDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;

            gbufferDesc.format = nvrhi::Format::R32_FLOAT;
            gbufferDesc.debugName = "GBufferDepth";
            m_GBufferDepth = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::RGBA16_FLOAT;
            gbufferDesc.debugName = "GBufferNormal";
            m_GBufferNormal = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::R8_UNORM;
            gbufferDesc.debugName = "AmbientOcclusion";
            m_AmbientOcclusion = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::RGBA16_FLOAT;
            gbufferDesc.debugName = "DirectBuffer";
            m_DirectBuffer = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::R32_FLOAT;
            gbufferDesc.debugName = "VisBuffer";
            m_VisBuffer = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.debugName = "ShadowBlurred";
            m_ShadowBlurred = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::RGBA16_FLOAT;
            gbufferDesc.debugName = "GeomNormal";
            m_GeomNormal = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::R10G10B10A2_UNORM;
            gbufferDesc.debugName = "NrdNormalRoughness";
            m_NrdNormalRoughness = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::R16_FLOAT;
            gbufferDesc.debugName = "NrdPenumbra";
            m_NrdPenumbra = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::RGBA8_UNORM;
            gbufferDesc.debugName = "NrdShadow";
            m_NrdShadow = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::RGBA8_UNORM;
            gbufferDesc.debugName = "NrdTranslucency";
            m_NrdTranslucency = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::RG16_FLOAT;
            gbufferDesc.debugName = "NrdMV";
            m_NrdMV = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.format = nvrhi::Format::RGBA16_FLOAT;
            gbufferDesc.debugName = "ReblurSpecIn";
            m_ReblurSpecIn = GetDevice()->createTexture(gbufferDesc);
            gbufferDesc.debugName = "ReblurSpecOut";
            m_ReblurSpecOut = GetDevice()->createTexture(gbufferDesc);
            gbufferDesc.debugName = "SpecFactor";
            m_SpecFactor = GetDevice()->createTexture(gbufferDesc);

            gbufferDesc.debugName = "ReprojMap";
            gbufferDesc.format = nvrhi::Format::RGBA32_FLOAT;
            m_ReprojMap = GetDevice()->createTexture(gbufferDesc);
            gbufferDesc.format = nvrhi::Format::RGBA16_FLOAT;

            for (int i = 0; i < 3; i++)
            {
                gbufferDesc.debugName = "DenoiseBuffer";
                m_DenoiseBuffer[i] = GetDevice()->createTexture(gbufferDesc);
            }

            nvrhi::TextureDesc historyDesc = desc;
            historyDesc.isRenderTarget = false;
            historyDesc.isUAV = true;
            historyDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
            for (int i = 0; i < 2; i++)
            {
                historyDesc.format = nvrhi::Format::R32_FLOAT;
                historyDesc.debugName = i == 0 ? "DepthHistory0" : "DepthHistory1";
                m_DepthHistory[i] = GetDevice()->createTexture(historyDesc);

                historyDesc.format = nvrhi::Format::RGBA32_FLOAT;
                historyDesc.debugName = i == 0 ? "Moments0" : "Moments1";
                m_Moments[i] = GetDevice()->createTexture(historyDesc);
            }

            const uint32_t tilesX = dm::div_ceil(renderWidth, 8);
            const uint32_t maskTilesY = dm::div_ceil(renderHeight, 4);
            const uint32_t metaTilesY = dm::div_ceil(renderHeight, 8);

            nvrhi::TextureDesc tileDesc = historyDesc;
            tileDesc.format = nvrhi::Format::R32_UINT;
            tileDesc.width = tilesX;
            tileDesc.height = maskTilesY;
            tileDesc.debugName = "ShadowMask";
            m_ShadowMask = GetDevice()->createTexture(tileDesc);

            tileDesc.height = metaTilesY;
            tileDesc.debugName = "TileMeta";
            m_TileMeta = GetDevice()->createTexture(tileDesc);

            if (fsrEnabled)
            {
                nvrhi::TextureDesc fsrDesc;
                fsrDesc.width = fbinfo.width;
                fsrDesc.height = fbinfo.height;
                fsrDesc.format = nvrhi::Format::RGBA16_FLOAT;
                fsrDesc.isUAV = true;
                fsrDesc.isRenderTarget = true;
                fsrDesc.keepInitialState = true;
                fsrDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
                fsrDesc.debugName = "FsrHdrOutput";
                m_FsrHdrOutput = GetDevice()->createTexture(fsrDesc);

                fsrDesc.width = renderWidth;
                fsrDesc.height = renderHeight;
                fsrDesc.format = nvrhi::Format::R32_FLOAT;
                fsrDesc.isRenderTarget = false;
                fsrDesc.debugName = "FsrDeviceDepth";
                m_FsrDeviceDepth = GetDevice()->createTexture(fsrDesc);

                m_FsrHdrFramebuffer = std::make_shared<engine::FramebufferFactory>(GetDevice());
                m_FsrHdrFramebuffer->RenderTargets = { m_FsrHdrOutput };

                render::Fsr3UpscalerPass::InitParameters fsrInit;
                fsrInit.inputWidth = renderWidth;
                fsrInit.inputHeight = renderHeight;
                fsrInit.outputWidth = fbinfo.width;
                fsrInit.outputHeight = fbinfo.height;
                m_Fsr3->Init(fsrInit);
            }

            m_HistoryIndex = 0;
            m_HasPrevViewProj = false;

            nvrhi::BindingSetDesc bindingSetDesc;
            bindingSetDesc.bindings = {
                nvrhi::BindingSetItem::ConstantBuffer(0, m_ConstantBuffer),
                nvrhi::BindingSetItem::ConstantBuffer(1, m_SkyCB),
                nvrhi::BindingSetItem::ConstantBuffer(2, m_FrameCB),
                nvrhi::BindingSetItem::RayTracingAccelStruct(0, m_TopLevelAS),
                nvrhi::BindingSetItem::StructuredBuffer_SRV(1, m_Scene->GetInstanceBuffer()),
                nvrhi::BindingSetItem::StructuredBuffer_SRV(2, m_Scene->GetGeometryBuffer()),
                nvrhi::BindingSetItem::StructuredBuffer_SRV(3, m_Scene->GetMaterialBuffer()),
                nvrhi::BindingSetItem::Sampler(0, m_CommonPasses->m_AnisotropicWrapSampler),
                nvrhi::BindingSetItem::Texture_UAV(0, m_ColorBuffer),
                nvrhi::BindingSetItem::Texture_UAV(1, m_GBufferDepth),
                nvrhi::BindingSetItem::Texture_UAV(2, m_GBufferNormal),
                nvrhi::BindingSetItem::Texture_UAV(3, m_DirectBuffer),
                nvrhi::BindingSetItem::Texture_UAV(4, m_VisBuffer),
                nvrhi::BindingSetItem::Texture_UAV(5, m_GeomNormal),
                nvrhi::BindingSetItem::Texture_UAV(6, m_NrdPenumbra),
                nvrhi::BindingSetItem::Texture_UAV(7, m_NrdNormalRoughness),
                nvrhi::BindingSetItem::Texture_UAV(8, m_NrdMV),
                nvrhi::BindingSetItem::Texture_UAV(9, m_ReblurSpecIn),
                nvrhi::BindingSetItem::Texture_UAV(10, m_SpecFactor),
                nvrhi::BindingSetItem::Texture_UAV(11, m_NrdTranslucency)
            };
            m_BindingSet = GetDevice()->createBindingSet(bindingSetDesc, m_BindingLayout);

            if (m_EnableNrd)
            {
                NrdPass::CreateParameters nrdParams;
                nrdParams.device = GetDevice();
                nrdParams.width = renderWidth;
                nrdParams.height = renderHeight;
                nrdParams.denoisers = { { m_NrdSigmaId, nrd::Denoiser::SIGMA_SHADOW_TRANSLUCENCY }, { m_NrdReblurId, nrd::Denoiser::REBLUR_SPECULAR } };
                if (!m_Nrd.Init(nrdParams))
                {
                    log::warning("NRD init failed; falling back to FFX shadow denoiser");
                    m_EnableNrd = false;
                }
                else
                {
                    log::info("NRD init OK (SIGMA shadows + REBLUR specular)");
                }
            }

            render::SsaoPass::CreateParameters ssaoCreateParams;
            ssaoCreateParams.dimensions = dm::int2(renderWidth, renderHeight);
            ssaoCreateParams.inputLinearDepth = true;
            ssaoCreateParams.octEncodedNormals = false;
            ssaoCreateParams.directionalOcclusion = false;
            ssaoCreateParams.numBindingSets = 1;
            m_SsaoPass = std::make_unique<render::SsaoPass>(GetDevice(), m_ShaderFactory, m_CommonPasses, ssaoCreateParams);
            m_SsaoPass->CreateBindingSet(m_GBufferDepth, m_GBufferNormal, m_AmbientOcclusion);

            m_SsaoParams.radiusWorld = 0.6f;
            m_SsaoParams.powerExponent = 2.f;
            m_SsaoParams.backgroundViewDepth = 100.f;

            for (int i = 0; i < 2; i++)
            {
                nvrhi::BindingSetDesc reprojectSetDesc;
                reprojectSetDesc.bindings = {
                    nvrhi::BindingSetItem::ConstantBuffer(0, m_ReprojectCB),
                    nvrhi::BindingSetItem::Texture_SRV(0, m_GBufferDepth),
                    nvrhi::BindingSetItem::Texture_SRV(1, m_GeomNormal),
                    nvrhi::BindingSetItem::Texture_SRV(2, m_DepthHistory[1 - i]),
                    nvrhi::BindingSetItem::Texture_UAV(0, m_ReprojMap),
                    nvrhi::BindingSetItem::Texture_UAV(1, m_DepthHistory[i])
                };
                m_ReprojectBindingSet[i] = GetDevice()->createBindingSet(reprojectSetDesc, m_ReprojectLayout);

                nvrhi::BindingSetDesc temporalSetDesc;
                temporalSetDesc.bindings = {
                    nvrhi::BindingSetItem::ConstantBuffer(0, m_TemporalCB),
                    nvrhi::BindingSetItem::Texture_SRV(0, m_VisBuffer),
                    nvrhi::BindingSetItem::Texture_SRV(1, m_ShadowMask),
                    nvrhi::BindingSetItem::Texture_SRV(2, m_Moments[1 - i]),
                    nvrhi::BindingSetItem::Texture_SRV(3, m_DenoiseBuffer[1]),
                    nvrhi::BindingSetItem::Texture_SRV(4, m_ReprojMap),
                    nvrhi::BindingSetItem::Texture_SRV(5, m_GBufferDepth),
                    nvrhi::BindingSetItem::Texture_SRV(6, m_GeomNormal),
                    nvrhi::BindingSetItem::Texture_SRV(7, m_DepthHistory[1 - i]),
                    nvrhi::BindingSetItem::Texture_UAV(0, m_Moments[i]),
                    nvrhi::BindingSetItem::Texture_UAV(1, m_DenoiseBuffer[0]),
                    nvrhi::BindingSetItem::Texture_UAV(2, m_TileMeta),
                    nvrhi::BindingSetItem::Sampler(0, m_CommonPasses->m_LinearClampSampler)
                };
                m_TemporalBindingSet[i] = GetDevice()->createBindingSet(temporalSetDesc, m_TemporalLayout);
            }

            nvrhi::BindingSetDesc bitpackSetDesc;
            bitpackSetDesc.bindings = {
                nvrhi::BindingSetItem::ConstantBuffer(0, m_BitpackCB),
                nvrhi::BindingSetItem::Texture_SRV(0, m_VisBuffer),
                nvrhi::BindingSetItem::Texture_UAV(0, m_ShadowMask)
            };
            m_BitpackBindingSet = GetDevice()->createBindingSet(bitpackSetDesc, m_BitpackLayout);

            const int spatialSource[3] = { 0, 1, 2 };
            const int spatialTarget[3] = { 1, 2, 0 };
            for (int pass = 0; pass < 3; pass++)
            {
                nvrhi::BindingSetDesc denoiseSetDesc;
                denoiseSetDesc.bindings = {
                    nvrhi::BindingSetItem::ConstantBuffer(0, m_AtrousCB[pass]),
                    nvrhi::BindingSetItem::Texture_SRV(0, m_DenoiseBuffer[spatialSource[pass]]),
                    nvrhi::BindingSetItem::Texture_SRV(1, m_TileMeta),
                    nvrhi::BindingSetItem::Texture_SRV(2, m_GeomNormal),
                    nvrhi::BindingSetItem::Texture_SRV(3, m_GBufferDepth),
                    nvrhi::BindingSetItem::Texture_UAV(0, m_DenoiseBuffer[spatialTarget[pass]])
                };
                m_DenoiseBindingSet[pass] = GetDevice()->createBindingSet(denoiseSetDesc, m_DenoiseLayout);
            }

            nvrhi::BindingSetDesc compositeSetDesc;
            compositeSetDesc.bindings = {
                nvrhi::BindingSetItem::ConstantBuffer(0, m_CompositeCB),
                nvrhi::BindingSetItem::Texture_SRV(0, m_AmbientOcclusion),
                nvrhi::BindingSetItem::Texture_SRV(1, m_GBufferDepth),
                nvrhi::BindingSetItem::Texture_SRV(2, m_DirectBuffer),
                nvrhi::BindingSetItem::Texture_SRV(3, m_VisBuffer),
                nvrhi::BindingSetItem::Texture_SRV(4, m_DenoiseBuffer[0]),
                nvrhi::BindingSetItem::Texture_SRV(5, m_ReblurSpecOut),
                nvrhi::BindingSetItem::Texture_SRV(6, m_SpecFactor),
                nvrhi::BindingSetItem::Texture_SRV(7, m_GeomNormal),
                nvrhi::BindingSetItem::Texture_UAV(0, m_ColorBuffer)
            };
            m_CompositeBindingSet = GetDevice()->createBindingSet(compositeSetDesc, m_CompositeLayout);

            nvrhi::BindingSetDesc compositeNoDenoiseSetDesc;
            compositeNoDenoiseSetDesc.bindings = {
                nvrhi::BindingSetItem::ConstantBuffer(0, m_CompositeCB),
                nvrhi::BindingSetItem::Texture_SRV(0, m_AmbientOcclusion),
                nvrhi::BindingSetItem::Texture_SRV(1, m_GBufferDepth),
                nvrhi::BindingSetItem::Texture_SRV(2, m_DirectBuffer),
                nvrhi::BindingSetItem::Texture_SRV(3, m_VisBuffer),
                nvrhi::BindingSetItem::Texture_SRV(4, m_VisBuffer),
                nvrhi::BindingSetItem::Texture_SRV(5, m_ReblurSpecOut),
                nvrhi::BindingSetItem::Texture_SRV(6, m_SpecFactor),
                nvrhi::BindingSetItem::Texture_UAV(0, m_ColorBuffer)
            };
            m_CompositeNoDenoiseBindingSet = GetDevice()->createBindingSet(compositeNoDenoiseSetDesc, m_CompositeLayout);

            nvrhi::BindingSetDesc compositeNrdSetDesc = compositeSetDesc;
            compositeNrdSetDesc.bindings[5] = nvrhi::BindingSetItem::Texture_SRV(4, m_NrdShadow);
            m_CompositeNrdBindingSet = GetDevice()->createBindingSet(compositeNrdSetDesc, m_CompositeLayout);

            nvrhi::BindingSetDesc compositeRawSetDesc = compositeNrdSetDesc;
            compositeRawSetDesc.bindings[5] = nvrhi::BindingSetItem::Texture_SRV(4, m_VisBuffer);
            m_CompositeRawBindingSet = GetDevice()->createBindingSet(compositeRawSetDesc, m_CompositeLayout);

            if (m_ShadowBlurPipeline)
            {
                nvrhi::BindingSetDesc blurSetDesc;
                blurSetDesc.bindings = {
                    nvrhi::BindingSetItem::ConstantBuffer(0, m_ShadowBlurCB),
                    nvrhi::BindingSetItem::Texture_SRV(0, m_VisBuffer),
                    nvrhi::BindingSetItem::Texture_SRV(1, m_GBufferDepth),
                    nvrhi::BindingSetItem::Texture_SRV(2, m_GeomNormal),
                    nvrhi::BindingSetItem::Texture_UAV(0, m_ShadowBlurred)
                };
                m_ShadowBlurBindingSet = GetDevice()->createBindingSet(blurSetDesc, m_ShadowBlurLayout);

                nvrhi::BindingSetDesc compositeCustomSetDesc = compositeNrdSetDesc;
                compositeCustomSetDesc.bindings[5] = nvrhi::BindingSetItem::Texture_SRV(4, m_ShadowBlurred);
                m_CompositeCustomBindingSet = GetDevice()->createBindingSet(compositeCustomSetDesc, m_CompositeLayout);
            }

            if (m_EnableCmaa2)
            {
                m_Cmaa2 = std::make_unique<Cmaa2Pass>();
                if (!m_Cmaa2->Init(GetDevice(), *m_ShaderFactory, fbinfo.width, fbinfo.height, m_LdrColor))
                {
                    log::warning("CMAA2 init failed; disabling anti-aliasing");
                    m_Cmaa2.reset();
                }
            }
        }

        nvrhi::Viewport windowViewport(static_cast<float>(renderWidth), static_cast<float>(renderHeight));
        m_View.SetViewport(windowViewport);
        m_View.SetMatrices(m_Camera.GetWorldToViewMatrix(), perspProjD3DStyleReverse(m_FovRad, windowViewport.width() / windowViewport.height(), 0.1f));
        m_FsrPrevJitter = m_FsrJitter;
        m_FsrJitter = dm::float2(0.f);
        m_View.SetPixelOffset(dm::float2(0.f));
        m_View.UpdateCache();

        if (m_StageUI)
            m_StageUI->SetCamera(m_View.GetViewProjectionMatrix(), m_Camera.GetPosition());

        if (!m_BloomPass)
        {
            m_BloomPass = std::make_unique<render::BloomPass>(GetDevice(), m_ShaderFactory, m_CommonPasses, m_HdrFramebuffer, m_View);
            render::ToneMappingPass::CreateParameters toneMappingCreateParams;
            m_ToneMappingPass = std::make_unique<render::ToneMappingPass>(GetDevice(), m_ShaderFactory, m_CommonPasses, m_LdrFramebuffer, m_View, toneMappingCreateParams);
        }

        m_CommandList->open();

        if (m_EcsStage)
        {
            for (ecs::Prim prim : m_EcsStage->GetPrims())
            {
                if (!prim.HasAttribute<ecs::ModelAttribute>() || !prim.HasAttribute<ecs::TransformAttribute>())
                    continue;

                ecs::TransformAttribute& t = prim.GetAttribute<ecs::TransformAttribute>();
                dm::dquat rotation(t.rotation.w, t.rotation.x, t.rotation.y, t.rotation.z);
                dm::double3 translation(t.translation.x, t.translation.y, t.translation.z);
                dm::double3 scaling(t.scaling.x, t.scaling.y, t.scaling.z);
                m_Scene->GetSceneGraph()->GetRootNode()->SetTransform(&translation, &rotation, &scaling);
                break;
            }
        }

        m_Scene->Refresh(m_CommandList, GetFrameIndex());
        BuildTLAS(m_CommandList, GetFrameIndex());
        
        LightingConstants constants = {};
        constants.ambientColor = float4(0.05f);
        m_View.FillPlanarViewConstants(constants.view);
        m_SunLight->irradiance = m_SunEnabled ? 4.f : 0.f;
        m_SunLight->FillLightConstants(constants.light);
        constants.numExtraLights = 0;
        for (size_t i = 0; i < m_AddedLights.size() && i < 8; i++)
        {
            m_AddedLights[i]->FillLightConstants(constants.extraLights[i]);
            constants.numExtraLights++;
        }
        m_CommandList->writeBuffer(m_ConstantBuffer, &constants, sizeof(constants));

        ProceduralSkyShaderParameters skyParams = {};
        const float savedSkyBrightness = m_SkyParams.brightness;
        if (!m_SkyEnabled)
            m_SkyParams.brightness = 0.f;
        render::SkyPass::FillShaderParameters(*m_SunLight, m_SkyParams, skyParams);
        m_SkyParams.brightness = savedSkyBrightness;
        m_CommandList->writeBuffer(m_SkyCB, &skyParams, sizeof(skyParams));

        dm::affine3 worldToView = m_Camera.GetWorldToViewMatrix();
        dm::float4x4 projection = perspProjD3DStyleReverse(m_FovRad, windowViewport.width() / windowViewport.height(), 0.1f);
        dm::float4x4 viewProj = affineToHomogeneous(worldToView) * projection;

        FrameConstants frameConstants = {};
        frameConstants.frameIndex = uint32_t(GetFrameIndex());
        frameConstants.pad0 = m_HasPrevViewProj ? 1u : 0u;
        frameConstants.prevViewProj = m_HasPrevViewProj ? m_PrevViewProj : viewProj;
        m_CommandList->writeBuffer(m_FrameCB, &frameConstants, sizeof(frameConstants));

        PlanarViewConstants viewConstants = {};
        m_View.FillPlanarViewConstants(viewConstants);

        ShadowDenoiseConstants shadowConstants = {};
        shadowConstants.matClipToView = viewConstants.matClipToView;
        shadowConstants.matViewToWorld = viewConstants.matViewToWorld;
        shadowConstants.matClipToWorld = viewConstants.matClipToWorld;
        shadowConstants.prevViewProj = m_HasPrevViewProj ? m_PrevViewProj : viewProj;
        shadowConstants.prevClipToView = m_HasPrevViewProj ? m_PrevClipToView : viewConstants.matClipToView;
        shadowConstants.texSize = dm::float4(
            float(renderWidth), float(renderHeight),
            1.f / float(renderWidth), 1.f / float(renderHeight));
        shadowConstants.clipToView = dm::float4(
            projection[2].w / projection[0].x,
            projection[2].w / projection[1].y, 0.f, 0.f);
        shadowConstants.misc = dm::float4(
            float(GetFrameIndex()),
            m_HasPrevViewProj ? 0.f : 1.f,
            0.01f,
            0.001f * (1080.f / float(renderHeight)));
        shadowConstants.filter = dm::float4(1.f, 0.f, 0.f, 0.f);

        m_PrevViewProj = viewProj;
        m_PrevClipToView = viewConstants.matClipToView;
        m_HasPrevViewProj = true;

        if (m_RayPipeline)
        {
            nvrhi::rt::State state;
            state.shaderTable = m_ShaderTable;
            state.bindings = { m_BindingSet, m_DescriptorTable->GetDescriptorTable() };
            m_CommandList->setRayTracingState(state);

            nvrhi::rt::DispatchRaysArguments args;
            args.width = renderWidth;
            args.height = renderHeight;
            m_CommandList->dispatchRays(args);
        }
        else if (m_ComputePipeline)
        {
            nvrhi::ComputeState state;
            state.pipeline = m_ComputePipeline;
            state.bindings = { m_BindingSet, m_DescriptorTable->GetDescriptorTable() };
            m_CommandList->setComputeState(state);

            m_CommandList->dispatch(
                dm::div_ceil(renderWidth, 16),
                dm::div_ceil(renderHeight, 16));
        }

        if (m_EnableNrd && m_NrdShadow)
        {
            auto toColumnMajor = [](const dm::float4x4& m, float* out) {
                for (int r = 0; r < 4; r++)
                    for (int c = 0; c < 4; c++)
                        out[c * 4 + r] = m[r][c];
            };

            dm::float4x4 worldToView = dm::affineToHomogeneous(m_View.GetViewMatrix());
            dm::float4x4 projection = m_View.GetProjectionMatrix(false);

            nrd::CommonSettings commonSettings = {};
            toColumnMajor(projection, commonSettings.viewToClipMatrix);
            toColumnMajor(m_HasPrevViewProj ? m_PrevProjection : projection, commonSettings.viewToClipMatrixPrev);
            toColumnMajor(worldToView, commonSettings.worldToViewMatrix);
            toColumnMajor(m_HasPrevViewProj ? m_PrevWorldToView : worldToView, commonSettings.worldToViewMatrixPrev);
            commonSettings.resourceSize[0] = commonSettings.rectSize[0] = uint16_t(renderWidth);
            commonSettings.resourceSize[1] = commonSettings.rectSize[1] = uint16_t(renderHeight);
            commonSettings.resourceSizePrev[0] = commonSettings.rectSizePrev[0] = uint16_t(renderWidth);
            commonSettings.resourceSizePrev[1] = commonSettings.rectSizePrev[1] = uint16_t(renderHeight);
            if (fsrEnabled)
            {
                commonSettings.cameraJitter[0] = -m_FsrJitter.x / float(renderWidth);
                commonSettings.cameraJitter[1] = -m_FsrJitter.y / float(renderHeight);
                commonSettings.cameraJitterPrev[0] = -m_FsrPrevJitter.x / float(renderWidth);
                commonSettings.cameraJitterPrev[1] = -m_FsrPrevJitter.y / float(renderHeight);
            }
            commonSettings.denoisingRange = 1000.f;
            commonSettings.disocclusionThreshold = 0.01f;
            commonSettings.frameIndex = GetFrameIndex();
            commonSettings.accumulationMode = m_HasPrevViewProj ? nrd::AccumulationMode::CONTINUE : nrd::AccumulationMode::CLEAR_AND_RESTART;

            nrd::SigmaSettings sigmaSettings = {};
            dm::float3 lightDir = -dm::normalize(dm::float3(constants.light.direction));
            sigmaSettings.lightDirection[0] = lightDir.x;
            sigmaSettings.lightDirection[1] = lightDir.y;
            sigmaSettings.lightDirection[2] = lightDir.z;
            sigmaSettings.planeDistanceSensitivity = 0.02f;
            sigmaSettings.maxStabilizedFrameNum = 7;

            m_Nrd.SetResource(nrd::ResourceType::IN_VIEWZ, m_GBufferDepth);
            m_Nrd.SetResource(nrd::ResourceType::IN_NORMAL_ROUGHNESS, m_NrdNormalRoughness);
            m_Nrd.SetResource(nrd::ResourceType::IN_PENUMBRA, m_NrdPenumbra);
            m_Nrd.SetResource(nrd::ResourceType::IN_MV, m_NrdMV);
            m_Nrd.SetResource(nrd::ResourceType::OUT_SHADOW_TRANSLUCENCY, m_NrdShadow);
            m_Nrd.SetResource(nrd::ResourceType::IN_TRANSLUCENCY, m_NrdTranslucency);
            m_Nrd.SetResource(nrd::ResourceType::IN_SPEC_RADIANCE_HITDIST, m_ReblurSpecIn);
            m_Nrd.SetResource(nrd::ResourceType::OUT_SPEC_RADIANCE_HITDIST, m_ReblurSpecOut);

            nrd::ReblurSettings reblurSettings = {};
            reblurSettings.maxAccumulatedFrameNum = 30;
            reblurSettings.maxFastAccumulatedFrameNum = 10;
            reblurSettings.hitDistanceParameters.A = 3.f;
            reblurSettings.hitDistanceParameters.B = 0.1f;
            reblurSettings.hitDistanceParameters.C = 20.f;

            if (!m_Nrd.Render(m_CommandList, commonSettings,
                { { m_NrdSigmaId, &sigmaSettings }, { m_NrdReblurId, &reblurSettings } },
                { m_NrdSigmaId, m_NrdReblurId }))
            {
                static bool nrdFailureLogged = false;
                if (!nrdFailureLogged)
                {
                    log::warning("NRD dispatch rejected (invalid denoiser or common settings); shadows/specular are not denoised");
                    nrdFailureLogged = true;
                }
            }

            m_PrevWorldToView = worldToView;
            m_PrevProjection = projection;
        }

        if (m_EnableSsao && m_SsaoPass && m_CompositePipeline)
        {
            CompositeConstants compositeConstants;
            compositeConstants.strength = 0.7f;
            compositeConstants.denVisSqrt = (m_EnableNrd && !m_EnableCustomShadow && !m_UseRawShadow) ? 1.f : 0.f;
            m_CommandList->writeBuffer(m_CompositeCB, &compositeConstants, sizeof(compositeConstants));

            m_SsaoPass->Render(m_CommandList, m_SsaoParams, m_View);

            const uint32_t passWidth = dm::div_ceil(renderWidth, 8);
            const uint32_t passHeight = dm::div_ceil(renderHeight, 8);
            const uint32_t tilesX = dm::div_ceil(renderWidth, 8);
            const uint32_t maskTilesY = dm::div_ceil(renderHeight, 4);

            bool denoiseRan = false;

            if (!m_EnableNrd && m_EnableShadowDenoise && m_ReprojectPipeline && m_BitpackPipeline && m_TemporalPipeline && m_DenoisePipeline)
            {
                m_CommandList->writeBuffer(m_ReprojectCB, &shadowConstants, sizeof(shadowConstants));
                nvrhi::ComputeState reprojectState;
                reprojectState.pipeline = m_ReprojectPipeline;
                reprojectState.bindings = { m_ReprojectBindingSet[m_HistoryIndex] };
                m_CommandList->setComputeState(reprojectState);
                m_CommandList->dispatch(passWidth, passHeight, 1);

                m_CommandList->writeBuffer(m_BitpackCB, &shadowConstants, sizeof(shadowConstants));
                nvrhi::ComputeState bitpackState;
                bitpackState.pipeline = m_BitpackPipeline;
                bitpackState.bindings = { m_BitpackBindingSet };
                m_CommandList->setComputeState(bitpackState);
                m_CommandList->dispatch(dm::div_ceil(tilesX, 4), dm::div_ceil(maskTilesY, 4), 1);

                m_CommandList->writeBuffer(m_TemporalCB, &shadowConstants, sizeof(shadowConstants));
                nvrhi::ComputeState temporalState;
                temporalState.pipeline = m_TemporalPipeline;
                temporalState.bindings = { m_TemporalBindingSet[m_HistoryIndex] };
                m_CommandList->setComputeState(temporalState);
                m_CommandList->dispatch(passWidth, passHeight, 1);

                m_HistoryIndex = 1 - m_HistoryIndex;

                for (int pass = 0; pass < 3; pass++)
                {
                    shadowConstants.filter.x = float(1 << pass);
                    m_CommandList->writeBuffer(m_AtrousCB[pass], &shadowConstants, sizeof(shadowConstants));

                    nvrhi::ComputeState denoiseState;
                    denoiseState.pipeline = m_DenoisePipeline;
                    denoiseState.bindings = { m_DenoiseBindingSet[pass] };
                    m_CommandList->setComputeState(denoiseState);
                    m_CommandList->dispatch(passWidth, passHeight, 1);
                }

                denoiseRan = true;
            }

            if (m_EnableCustomShadow && m_ShadowBlurPipeline && m_ShadowBlurBindingSet)
            {
                m_CommandList->writeBuffer(m_ShadowBlurCB, &shadowConstants, sizeof(shadowConstants));
                nvrhi::ComputeState blurState;
                blurState.pipeline = m_ShadowBlurPipeline;
                blurState.bindings = { m_ShadowBlurBindingSet };
                m_CommandList->setComputeState(blurState);
                m_CommandList->dispatch(passWidth, passHeight, 1);
            }

            nvrhi::ComputeState compositeState;
            compositeState.pipeline = m_CompositePipeline;
            if (m_UseRawShadow && m_CompositeRawBindingSet)
                compositeState.bindings = { m_CompositeRawBindingSet };
            else if (m_EnableCustomShadow && m_CompositeCustomBindingSet)
                compositeState.bindings = { m_CompositeCustomBindingSet };
            else if (m_EnableNrd && m_CompositeNrdBindingSet)
                compositeState.bindings = { m_CompositeNrdBindingSet };
            else
                compositeState.bindings = { denoiseRan ? m_CompositeBindingSet : m_CompositeNoDenoiseBindingSet };
            m_CommandList->setComputeState(compositeState);
            m_CommandList->dispatch(passWidth, passHeight, 1);
        }

        nvrhi::ITexture* finalHdrColor = m_ColorBuffer;
        engine::ICompositeView* finalView = &m_View;
        std::shared_ptr<engine::FramebufferFactory> finalHdrFramebuffer = m_HdrFramebuffer;

        if (fsrEnabled && m_FsrHdrOutput && m_FsrDeviceDepth && m_FsrDepthPipeline && m_Fsr3->IsInitialized())
        {
            nvrhi::BindingSetDesc depthSetDesc;
            depthSetDesc.bindings = {
                nvrhi::BindingSetItem::Texture_SRV(0, m_GBufferDepth),
                nvrhi::BindingSetItem::Texture_UAV(0, m_FsrDeviceDepth)
            };
            nvrhi::BindingSetHandle depthSet = GetDevice()->createBindingSet(depthSetDesc, m_FsrDepthLayout);
            nvrhi::ComputeState depthState;
            depthState.pipeline = m_FsrDepthPipeline;
            depthState.bindings = { depthSet };
            m_CommandList->setComputeState(depthState);
            m_CommandList->dispatch(dm::div_ceil(renderWidth, 8), dm::div_ceil(renderHeight, 8), 1);

            m_FsrDisplayView = m_View;
            m_FsrDisplayView.SetViewport(nvrhi::Viewport(float(fbinfo.width), float(fbinfo.height)));
            m_FsrDisplayView.SetPixelOffset(dm::float2(0.f));
            m_FsrDisplayView.UpdateCache();

            render::Fsr3UpscalerPass::EvaluateParameters fsrParams;
            fsrParams.inputColor = m_ColorBuffer;
            fsrParams.inputDepth = m_FsrDeviceDepth;
            fsrParams.motionVectors = m_NrdMV;
            fsrParams.outputColor = m_FsrHdrOutput;
            fsrParams.motionVectorsInUvSpace = true;
            fsrParams.sharpness = m_FsrSharpness;
            fsrParams.cameraNear = 0.1f;
            fsrParams.cameraFovY = dm::PI_f * 0.25f;
            fsrParams.resetHistory = !m_HasPrevViewProj;
            m_Fsr3->Evaluate(m_CommandList, fsrParams, m_FsrDisplayView);

            finalHdrColor = m_FsrHdrOutput;
            finalView = &m_FsrDisplayView;
            finalHdrFramebuffer = m_FsrHdrFramebuffer;
        }

        if (m_EnableBloom && m_BloomPass)
        {
            m_BloomPass->Render(m_CommandList, finalHdrFramebuffer, *finalView, finalHdrColor, 8.0f, 0.15f);
        }

        if (m_EnableToneMapping && m_ToneMappingPass)
        {
            render::ToneMappingParameters toneMappingParams;
            toneMappingParams.enableColorLUT = false;
            toneMappingParams.exposureBias = -1.0f;
            m_ToneMappingPass->SimpleRender(m_CommandList, toneMappingParams, *finalView, finalHdrColor);
            if (m_Cmaa2)
                m_Cmaa2->Execute(m_CommandList);
            m_CommonPasses->BlitTexture(m_CommandList, framebuffer, m_Cmaa2 ? m_Cmaa2->GetOutput() : m_LdrColor.Get(), m_BindingCache.get());
        }
        else
        {
            m_CommonPasses->BlitTexture(m_CommandList, framebuffer, finalHdrColor, m_BindingCache.get());
        }

        m_CommandList->close();
        GetDevice()->executeCommandList(m_CommandList);
        CaptureShadowDebug();
    }

    void DumpDebugTexture(nvrhi::ITexture* tex, nvrhi::Format fmt, const char* name, int frame)
    {
        if (!tex)
            return;
        const auto& d = tex->getDesc();
        auto staging = GetDevice()->createStagingTexture(d, nvrhi::CpuAccessMode::Read);
        if (!staging)
            return;
        nvrhi::CommandListHandle cl = GetDevice()->createCommandList();
        cl->open();
        cl->copyTexture(staging, nvrhi::TextureSlice(), tex, nvrhi::TextureSlice());
        cl->close();
        GetDevice()->executeCommandList(cl);
        GetDevice()->waitForIdle();
        size_t rowPitch = 0;
        void* data = GetDevice()->mapStagingTexture(staging, nvrhi::TextureSlice(), nvrhi::CpuAccessMode::Read, &rowPitch);
        if (!data)
            return;
        char path[256];
        snprintf(path, sizeof(path), "/tmp/kilo/dbg_%s_f%d.ppm", name, frame);
        FILE* f = fopen(path, "wb");
        if (f)
        {
            fprintf(f, "P6\n%u %u\n255\n", d.width, d.height);
            for (uint32_t y = 0; y < d.height; y++)
            {
                const uint8_t* row = (const uint8_t*)data + y * rowPitch;
                for (uint32_t x = 0; x < d.width; x++)
                {
                    uint8_t r, g, b;
                    if (fmt == nvrhi::Format::R32_FLOAT)
                    {
                        float v = ((const float*)row)[x];
                        v = v < 0 ? 0 : (v > 1 ? 1 : v);
                        r = g = b = (uint8_t)(v * 255);
                    }
                    else
                    {
                        const uint8_t* p = row + x * 4;
                        r = p[0]; g = p[1]; b = p[2];
                    }
                    fputc(r, f); fputc(g, f); fputc(b, f);
                }
            }
            fclose(f);
        }
        GetDevice()->unmapStagingTexture(staging);
    }

    void CaptureShadowDebug()
    {
        int fi = (int)GetFrameIndex();
        if (!getenv("RT_SHADOW_DEBUG"))
            return;
        if (fi == 40 || fi == 41 || fi == 80)
        {
            DumpDebugTexture(m_VisBuffer, nvrhi::Format::R32_FLOAT, "vis", fi);
            DumpDebugTexture(m_NrdShadow, nvrhi::Format::RGBA8_UNORM, "nrd", fi);
            DumpDebugTexture(m_LdrColor, nvrhi::Format::SRGBA8_UNORM, "final", fi);
        }
    }

    void RenderRasterized(nvrhi::IFramebuffer* framebuffer, const dm::affine3& worldToView)
    {
        const auto& fbinfo = framebuffer->getFramebufferInfo();

        if (!m_RasterColor)
        {
            nvrhi::TextureDesc desc;
            desc.width = fbinfo.width;
            desc.height = fbinfo.height;
            desc.format = nvrhi::Format::RGBA16_FLOAT;
            desc.isRenderTarget = true;
            desc.keepInitialState = true;
            desc.initialState = nvrhi::ResourceStates::RenderTarget;
            desc.debugName = "RasterColor";
            m_RasterColor = GetDevice()->createTexture(desc);

            nvrhi::TextureDesc depthDesc = desc;
            depthDesc.format = nvrhi::Format::D32;
            depthDesc.isRenderTarget = true;
            depthDesc.initialState = nvrhi::ResourceStates::DepthWrite;
            depthDesc.debugName = "RasterDepth";
            m_RasterDepth = GetDevice()->createTexture(depthDesc);

            m_RasterFramebuffer = std::make_shared<engine::FramebufferFactory>(GetDevice());
            m_RasterFramebuffer->RenderTargets = { m_RasterColor };
            m_RasterFramebuffer->DepthTarget = m_RasterDepth;
        }

        if (!m_ForwardPass)
        {
            m_ForwardPass = std::make_unique<render::ForwardShadingPass>(GetDevice(), m_CommonPasses);
            render::ForwardShadingPass::CreateParameters forwardParams;
            forwardParams.useInputAssembler = true;
            m_ForwardPass->Init(*m_ShaderFactory, forwardParams);
            m_OpaqueDrawStrategy = std::make_unique<render::InstancedOpaqueDrawStrategy>();
            m_TransparentDrawStrategy = std::make_unique<render::TransparentDrawStrategy>();
        }

        nvrhi::Viewport windowViewport(float(fbinfo.width), float(fbinfo.height));
        m_RasterView.SetViewport(windowViewport);
        m_RasterView.SetMatrices(worldToView, perspProjD3DStyleReverse(m_FovRad, windowViewport.width() / windowViewport.height(), 0.1f));
        m_RasterView.UpdateCache();

        if (!m_RasterSkyPass)
            m_RasterSkyPass = std::make_unique<render::SkyPass>(GetDevice(), m_ShaderFactory, m_CommonPasses, m_RasterFramebuffer, m_RasterView);

        if (!m_LdrColor)
        {
            nvrhi::TextureDesc ldrDesc;
            ldrDesc.width = fbinfo.width;
            ldrDesc.height = fbinfo.height;
            ldrDesc.format = nvrhi::Format::SRGBA8_UNORM;
            ldrDesc.isRenderTarget = true;
            ldrDesc.keepInitialState = true;
            ldrDesc.initialState = nvrhi::ResourceStates::RenderTarget;
            ldrDesc.debugName = "RasterLdr";
            m_LdrColor = GetDevice()->createTexture(ldrDesc);
            m_LdrFramebuffer = std::make_shared<engine::FramebufferFactory>(GetDevice());
            m_LdrFramebuffer->RenderTargets = { m_LdrColor };
        }

        if (!m_ToneMappingPass)
        {
            render::ToneMappingPass::CreateParameters toneParams;
            m_ToneMappingPass = std::make_unique<render::ToneMappingPass>(GetDevice(), m_ShaderFactory, m_CommonPasses, m_LdrFramebuffer, m_RasterView, toneParams);
        }

        m_CommandList->open();

        m_Scene->Refresh(m_CommandList, GetFrameIndex());

        nvrhi::utils::ClearColorAttachment(m_CommandList, m_RasterFramebuffer->GetFramebuffer(m_RasterView), 0, nvrhi::Color(0.f, 0.f, 0.f, 1.f));
        nvrhi::utils::ClearDepthStencilAttachment(m_CommandList, m_RasterFramebuffer->GetFramebuffer(m_RasterView), 0.f, 0);

        m_RasterSkyPass->Render(m_CommandList, m_RasterView, *m_SunLight, m_SkyParams);

        m_SunLight->irradiance = m_SunEnabled ? 4.f : 0.f;
        render::ForwardShadingPass::Context forwardContext;
        m_ForwardPass->PrepareLights(forwardContext, m_CommandList, m_Scene->GetSceneGraph()->GetLights(), dm::float3(0.05f), dm::float3(0.05f), {});

        auto rootNode = m_Scene->GetSceneGraph()->GetRootNode();
        render::RenderCompositeView(m_CommandList, &m_RasterView, &m_RasterView, *m_RasterFramebuffer,
            rootNode, *m_OpaqueDrawStrategy, *m_ForwardPass, forwardContext);
        render::RenderCompositeView(m_CommandList, &m_RasterView, &m_RasterView, *m_RasterFramebuffer,
            rootNode, *m_TransparentDrawStrategy, *m_ForwardPass, forwardContext);

        render::ToneMappingParameters toneMappingParams;
        toneMappingParams.enableColorLUT = false;
        toneMappingParams.exposureBias = -1.0f;
        m_ToneMappingPass->SimpleRender(m_CommandList, toneMappingParams, m_RasterView, m_RasterColor);
        m_CommonPasses->BlitTexture(m_CommandList, framebuffer, m_LdrColor, m_BindingCache.get());

        m_CommandList->close();
        GetDevice()->executeCommandList(m_CommandList);
    }

};

#ifdef WIN32
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow)
#else
int main(int __argc, const char** __argv)
#endif
{
    nvrhi::GraphicsAPI api = app::GetGraphicsAPIFromCommandLine(__argc, __argv);
    app::DeviceManager* deviceManager = app::DeviceManager::Create(api);

    app::DeviceCreationParameters deviceParams;
    deviceParams.enableRayTracingExtensions = true;

    bool useRayQuery = false;
    bool enableCmaa2 = false;
    std::filesystem::path sceneFileName = app::GetDirectoryWithExecutable().parent_path() / "media/intel-sponza.scene.json";
    std::filesystem::path stageFileName = app::GetDirectoryWithExecutable().parent_path() / "stages/intel_sponza.stage";
    for (int i = 1; i < __argc; i++)
    {
        if (strcmp(__argv[i], "-rayQuery") == 0)
        {
            useRayQuery = true;
        }
        else if (strcmp(__argv[i], "-debug") == 0)
        {
            deviceParams.enableDebugRuntime = true;
            deviceParams.enableNvrhiValidationLayer = true;
        }
        else if (strcmp(__argv[i], "-cmaa2") == 0)
        {
            enableCmaa2 = true;
        }
        else if (__argv[i][0] != '-')
        {
            std::filesystem::path argPath = __argv[i];
            if (argPath.is_relative())
                argPath = app::GetDirectoryWithExecutable().parent_path() / argPath;

            if (argPath.extension() == ".stage")
                stageFileName = argPath;
            else
                sceneFileName = argPath;
        }
    }

    if (!deviceManager->CreateWindowDeviceAndSwapChain(deviceParams, g_WindowTitle))
    {
        log::fatal("Cannot initialize a graphics device with the requested parameters");
        return 1;
    }

    if (!useRayQuery && !deviceManager->GetDevice()->queryFeatureSupport(nvrhi::Feature::RayTracingPipeline))
    {
        log::fatal("The graphics device does not support Ray Tracing Pipelines");
        return 1;
    }

    if (useRayQuery && !deviceManager->GetDevice()->queryFeatureSupport(nvrhi::Feature::RayQuery))
    {
        log::fatal("The graphics device does not support Ray Queries");
        return 1;
    }

    {
        BindlessRayTracing example(deviceManager);
        example.SetCmaa2Enabled(enableCmaa2);
        if (example.Init(useRayQuery, sceneFileName, stageFileName))
        {
            deviceManager->AddRenderPassToBack(&example);
            example.AddUIRenderPass();
            deviceManager->RunMessageLoop();
            example.RemoveUIRenderPass();
            deviceManager->RemoveRenderPass(&example);
        }
    }
    
    deviceManager->Shutdown();

    delete deviceManager;

    return 0;
}
