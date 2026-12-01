# Hybrid Shadows — Plan de integración (rt_bindless)

Objetivo: sombras del sol **rasterizadas (shadow map + PCF)** estables y baratas, manteniendo el **RT** para primario/reflejos.
Es el núcleo de FidelityFX Hybrid Shadows sin la complejidad del classifier por tiles. Opcional al final: classifier FFX + RT solo en penumbra.

Estado base: NRD (SIGMA + REBLUR) ya commiteado (`25173dd`). `rt_bindless` es puro RT; el engine YA tiene rasterización (`DepthPass`, `PlanarShadowMap`, `CascadedShadowMap`, `MaterialBindingCache`, `RenderCompositeView`). `m_Scene` es `engine::Scene` con `SceneGraph` compatible.

---

## Etapa 1 — Shadow map del sol (rasterización)

Meta: renderizar Sponza a un shadow map direccional cada frame y verlo en debug. Commiteable por sí sola.

### 1.1 Miembros nuevos (rt_bindless.cpp)
```cpp
#include <donut/render/PlanarShadowMap.h>
#include <donut/render/DepthPass.h>
#include <donut/engine/MaterialBindingCache.h>
#include <donut/engine/FramebufferFactory.h>
#include <donut/render/DrawStrategy.h>

std::unique_ptr<render::PlanarShadowMap> m_ShadowMap;
std::unique_ptr<render::DepthPass> m_DepthPass;
std::shared_ptr<engine::MaterialBindingCache> m_ShadowMaterialBindings;
std::unique_ptr<engine::FramebufferFactory> m_ShadowFramebufferFactory;
bool m_EnableRasterShadows = true;
bool m_DebugShadowMap = false;
```

### 1.2 Creación (Init, junto a m_CommonPasses / m_ShaderFactory)
- `m_ShadowMap = make_unique<render::PlanarShadowMap>(GetDevice(), 2048, nvrhi::Format::D32);`
- `m_ShadowMaterialBindings = make_shared<engine::MaterialBindingCache>(GetDevice(), nvrhi::ShaderType::Pixel, /*registerSpace*/0, /*registerSpaceIsDescriptorSet*/false, bindings, sampler, fallbackTexture);`
  - `bindings`: vector de `MaterialResourceBinding` para las texturas de material (base color/normal/etc.) en los registros que use el pixel shader de depth (alpha test). Ver `GBufferFillPass`/`ForwardShadingPass` para la lista exacta.
  - `sampler`: `m_CommonPasses->m_AnisotropicWrapSampler`; `fallbackTexture`: textura blanca del engine.
- `DepthPass::CreateParameters dp; dp.materialBindings = m_ShadowMaterialBindings; dp.useInputAssembler = false; dp.slopeScaledDepthBias = 2.f; dp.depthBias = 2;`
- `m_DepthPass = make_unique<render::DepthPass>(GetDevice(), m_CommonPasses); m_DepthPass->Init(*m_ShaderFactory, dp);`
- `m_ShadowFramebufferFactory = make_unique<engine::FramebufferFactory>(GetDevice()); m_ShadowFramebufferFactory->DepthTarget = m_ShadowMap->GetTexture();`

### 1.3 Setup por frame (en Render, antes del RT dispatch)
```cpp
dm::box3 sceneBounds = m_Scene->GetSceneGraph()->GetRootNode()->GetGlobalBoundingBox();
m_ShadowMap->SetupWholeSceneDirectionalLightView(*m_SunLight, sceneBounds, /*fadeRangeWorld*/0.f);
m_ShadowMap->SetLitOutOfBounds(true);
```
Usar `SetupDynamicDirectionalLightView` con anchor = centro de escena si se quiere estabilizar el texel snapping al mover (evita shimmer).

### 1.4 Draw strategy desde la escena
Construir `render::DrawItem` por cada `MeshInstance` de `GetSceneGraph()->GetMeshInstances()`:
```cpp
std::vector<render::DrawItem> drawItems;
for (auto& inst : m_Scene->GetSceneGraph()->GetMeshInstances()) {
    auto mesh = inst->GetMesh();
    for (auto& geo : mesh->geometries) {
        render::DrawItem di;
        di.instance = inst.get();
        di.mesh = mesh.get();
        di.geometry = geo.get();
        di.material = geo->material.get();
        di.buffers = mesh->buffers.get();
        di.cullMode = nvrhi::RasterCullMode::Back;
        di.distanceToCamera = 0;
        drawItems.push_back(di);
    }
}
render::PassthroughDrawStrategy drawStrategy;
drawStrategy.SetData(drawItems.data(), uint32_t(drawItems.size()));
```
Nota: verificar transform de instancia — `DepthPass` usa el nodo del SceneGraph (`GetNode()->GetGlobalTransform()`). Si los DrawItem necesitan transform, usar `InstancedOpaqueDrawStrategy` o settear el nodo. Confirmar con `GBufferFillPass::SetupInputBuffers`.

### 1.5 Render del shadow map
```cpp
m_ShadowMap->Clear(m_CommandList);
render::DepthPass::Context ctx;
auto view = m_ShadowMap->GetPlanarView();
render::RenderView(m_CommandList, view.get(), view.get(),
    m_ShadowFramebufferFactory->GetFramebuffer(*view),
    drawStrategy, *m_DepthPass, ctx, false);
```
(Para escena completa con nodos: `RenderCompositeView` con `GetView()` + rootNode.)

### 1.6 Debug
Blitear `m_ShadowMap->GetTexture()` a una esquina o pantalla completa con `m_CommonPasses->BlitTexture` cuando `m_DebugShadowMap`. Toggle por tecla/UI.

**Verificación etapa 1:** el shadow map muestra la silueta de Sponza desde el sol, estable al mover. Commitear.

---

## Etapa 2 — PCF en el shader RT (reemplazar shadow rays)

Meta: `computeSunVisibility` muestrea el shadow map en vez de trazar rayos. Sombras estables, sin shadow rays → más fps.

### 2.1 Bindear shadow map al RT shader
- Textura: `m_ShadowMap->GetTexture()` como SRV (nuevo registro, ej. `t4`) + sampler de comparación (PCF) o sampler lineal.
- Constantes: `GetWorldToUvzwMatrix()` (world → light UV+depth) en un CB (agregar a `FrameConstants` o `LightingConstants`).
- Layout/binding set del RT: agregar el SRV + sampler.

### 2.2 Shader (rt_bindless.hlsl)
```hlsl
Texture2D t_ShadowMap : register(t4);
SamplerComparisonState s_ShadowSampler : register(s1);

float computeSunVisibilityRaster(float3 worldPos, float3 n)
{
    float4 uvzw = mul(float4(worldPos + n * 0.002, 1.0), g_Shadow.worldToUvzw);
    float3 proj = uvzw.xyz / uvzw.w;
    if (any(proj.xy < 0) || any(proj.xy > 1) || proj.z > 1) return 1.0;
    float bias = 0.001;
    float sum = 0;
    [unroll] for (int y = -1; y <= 1; y++)
    [unroll] for (int x = -1; x <= 1; x++)
        sum += t_ShadowMap.SampleCmpLevelZero(s_ShadowSampler, proj.xy + float2(x,y)/2048.0, proj.z - bias);
    return sum / 9.0;
}
```
- Reemplazar la llamada a `computeSunVisibility` por `computeSunVisibilityRaster` cuando `m_EnableRasterShadows`.
- `distanceToOccluder` para SIGMA: si se usa shadow map, setear `NRD_FP16_MAX` (lit) o un valor fijo; o desactivar SIGMA (el shadow map ya es estable).

### 2.3 Constantes C++
- Agregar `dm::float4x4 worldToUvzw` al CB correspondiente y subirlo: `shadowConstants.worldToUvzw = m_ShadowMap->GetWorldToUvzwMatrix();`

**Verificación etapa 2:** sombras limpias y estables al mover, sin flicker; fps sube (sin shadow rays). Reflejos RT intactos. Commitear.

---

## Etapa 3 (opcional) — FFX Classifier + RT solo en penumbra

Meta: shadow map para lit/shadow, RT solo donde hay penumbra (precisión de RT donde importa).

1. Copiar headers GPU de FFX: `sdk/include/FidelityFX/gpu/classifier/*` + `ffx_core.h` al proyecto.
2. Implementar `ffx_classifier_shadows_callbacks_hlsl.h` leyendo depth/normal/shadow map del engine.
3. Compilar `ffx_classifier_shadows_pass.hlsl` a SPIR-V (Slang/DXC), dispatch NVRHI → tile list (`RWStructuredBuffer<uint4>`) + counter + rayHitMask (`RWTexture2D<uint>`).
4. Kernel RT por tiles (basado en `samples/hybridshadows/shaders/traceshadows.hlsl`): lanzar rayos solo en tiles clasificados, con `minT`/`maxT` del tile.
5. Denoise de la penumbra con SIGMA (ya integrado).

Referencia: `~/Downloads/FidelityFX-SDK-v1.1.4.zip` → `samples/hybridshadows/`, `docs/samples/hybrid-shadows.md`, `docs/techniques/classifier.md`.

---

## APIs clave (verificadas)
- `render::PlanarShadowMap(device, resolution, format)`; `SetupWholeSceneDirectionalLightView(light, sceneBounds, fade)`; `SetupDynamicDirectionalLightView(light, anchor, halfSize, ...)`; `GetPlanarView()`; `GetTexture()`; `GetWorldToUvzwMatrix()`; `Clear()`; `SetLitOutOfBounds()`.
- `render::DepthPass(device, commonPasses)`; `Init(shaderFactory, params)`; `params.materialBindings`, `useInputAssembler`, `depthBias`, `slopeScaledDepthBias`.
- `engine::MaterialBindingCache(device, shaderType, registerSpace, registerSpaceIsDescriptorSet, bindings, sampler, fallbackTexture)`.
- `engine::FramebufferFactory(device)`; `.DepthTarget`; `.GetFramebuffer(view)`.
- `render::RenderView(cmdList, view, viewPrev, framebuffer, drawStrategy, pass, ctx, materialEvents)` / `RenderCompositeView(...)`.
- `render::PassthroughDrawStrategy` / `InstancedOpaqueDrawStrategy`; `render::DrawItem{instance, mesh, geometry, material, buffers, cullMode, distanceToCamera}`.
- `m_Scene->GetSceneGraph()->GetMeshInstances()`; `GetRootNode()->GetGlobalBoundingBox()`.

## Riesgos / notas
- El puente rasterización (MaterialBindingCache + draw strategy) es código nuevo; rt_bindless hoy usa bindless, no MaterialBindingCache. Verificar transforms de instancia en DepthPass.
- PCF bias y texel snapping: ajustar para evitar acne/shimmer. `SetupDynamicDirectionalLightView` estabiliza texels al mover.
- Mantener SIGMA/REBLUR para reflejos; la sombra rasterizada no necesita denoiser.
- Commitear cada etapa verificada antes de la siguiente.
