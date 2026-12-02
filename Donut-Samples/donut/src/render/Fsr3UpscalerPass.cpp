#include <donut/render/Fsr3UpscalerPass.h>
#include <donut/engine/ShaderFactory.h>
#include <donut/engine/View.h>
#include <donut/engine/CommonRenderPasses.h>
#include <donut/core/log.h>
#include <nvrhi/utils.h>

#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>

using namespace donut;
using namespace donut::render;
using namespace nvrhi;

namespace
{
    enum PassIndex
    {
        PassPrepareInputs = 0,
        PassLumaPyramid,
        PassShadingChangePyramid,
        PassShadingChange,
        PassPrepareReactivity,
        PassLumaInstability,
        PassAccumulate,
        PassRcas,
    };

    const char* g_passNames[Fsr3UpscalerPass::PassCount] = {
        "ffx_fsr3upscaler_prepare_inputs_pass",
        "ffx_fsr3upscaler_luma_pyramid_pass",
        "ffx_fsr3upscaler_shading_change_pyramid_pass",
        "ffx_fsr3upscaler_shading_change_pass",
        "ffx_fsr3upscaler_prepare_reactivity_pass",
        "ffx_fsr3upscaler_luma_instability_pass",
        "ffx_fsr3upscaler_accumulate_pass",
        "ffx_fsr3upscaler_rcas_pass",
    };

    float lanczos2(float x)
    {
        if (std::abs(x) < 1e-6f)
            return 1.f;
        const float pi = dm::PI_f;
        return (std::sin(pi * x) / (pi * x)) * (std::sin(0.5f * pi * x) / (0.5f * pi * x));
    }

    uint32_t mipCount(uint32_t w, uint32_t h)
    {
        uint32_t m = 1;
        while (w > 1 || h > 1)
        {
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
            m++;
        }
        return m;
    }

    uint16_t floatToHalf(float f)
    {
        uint32_t x;
        std::memcpy(&x, &f, sizeof(x));
        const uint32_t sign = (x >> 16) & 0x8000u;
        const int32_t exp = int32_t((x >> 23) & 0xffu) - 127 + 15;
        const uint32_t mant = x & 0x7fffffu;
        if (exp <= 0)
            return uint16_t(sign);
        if (exp >= 31)
            return uint16_t(sign | 0x7c00u);
        return uint16_t(sign | uint32_t(exp << 10) | (mant >> 13));
    }
}

Fsr3UpscalerPass::Fsr3UpscalerPass(IDevice* device, engine::ShaderFactory& shaderFactory, std::string shaderMount)
    : m_device(device)
    , m_shaderFactory(&shaderFactory)
    , m_shaderMount(std::move(shaderMount))
{
    const SamplerDesc pointDesc = SamplerDesc().setAllFilters(false).setAllAddressModes(SamplerAddressMode::Clamp);
    m_pointClampSampler = m_device->createSampler(pointDesc);
    const SamplerDesc linearDesc = SamplerDesc().setAllFilters(true).setAllAddressModes(SamplerAddressMode::Clamp);
    m_linearClampSampler = m_device->createSampler(linearDesc);
}

Fsr3UpscalerPass::~Fsr3UpscalerPass() = default;

void Fsr3UpscalerPass::Init(const InitParameters& params)
{
    m_init = params;
    m_initialized = false;
    m_firstFrame = true;
    m_frameIndex = 0;
    m_historyIndex = 0;
    m_previousJitter = dm::float2(0.f);
    m_previousPreExposure = 1.f;

    CreateResources();
    CreatePipelines();

    m_constantsBuffer = m_device->createBuffer(utils::CreateVolatileConstantBufferDesc(sizeof(Constants), "Fsr3Constants", engine::c_MaxRenderPassConstantBufferVersions));
    m_spdConstantsBuffer = m_device->createBuffer(utils::CreateVolatileConstantBufferDesc(sizeof(SpdConstants), "Fsr3SpdConstants", engine::c_MaxRenderPassConstantBufferVersions));
    m_rcasConstantsBuffer = m_device->createBuffer(utils::CreateVolatileConstantBufferDesc(sizeof(RcasConstants), "Fsr3RcasConstants", engine::c_MaxRenderPassConstantBufferVersions));

    m_initialized = true;
}

void Fsr3UpscalerPass::CreateResources()
{
    const uint32_t rw = m_init.inputWidth;
    const uint32_t rh = m_init.inputHeight;
    const uint32_t uw = m_init.outputWidth;
    const uint32_t uh = m_init.outputHeight;
    const uint32_t hw = std::max(1u, rw / 2);
    const uint32_t hh = std::max(1u, rh / 2);

    auto makeTex = [&](uint32_t w, uint32_t h, Format format, uint32_t mips, bool uav, ResourceStates state, const char* name)
    {
        TextureDesc desc;
        desc.width = w;
        desc.height = h;
        desc.mipLevels = mips;
        desc.format = format;
        desc.isUAV = uav;
        desc.isRenderTarget = false;
        desc.keepInitialState = true;
        desc.initialState = state;
        desc.debugName = name;
        return m_device->createTexture(desc);
    };

    for (int i = 0; i < 2; i++)
    {
        m_internalUpscaled[i] = makeTex(uw, uh, Format::RGBA16_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3InternalUpscaled");
        m_accumulation[i] = makeTex(rw, rh, Format::R8_UNORM, 1, true, ResourceStates::UnorderedAccess, "Fsr3Accumulation");
        m_lumaHistory[i] = makeTex(rw, rh, Format::RGBA16_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3LumaHistory");
        m_luma[i] = makeTex(rw, rh, Format::R16_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3Luma");
    }

    m_frameInfo = makeTex(1, 1, Format::RGBA32_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3FrameInfo");
    m_newLocks = makeTex(uw, uh, Format::R8_UNORM, 1, true, ResourceStates::UnorderedAccess, "Fsr3NewLocks");

    uint32_t spdMips = std::max(6u, mipCount(rw, rh));
    m_spdMips = makeTex(hw, hh, Format::RG16_FLOAT, spdMips, true, ResourceStates::UnorderedAccess, "Fsr3SpdMips");
    m_spdAtomicCounter = makeTex(1, 1, Format::R32_UINT, 1, true, ResourceStates::UnorderedAccess, "Fsr3SpdAtomic");
    m_dilatedReactiveMasks = makeTex(rw, rh, Format::RGBA8_UNORM, 1, true, ResourceStates::UnorderedAccess, "Fsr3DilatedReactive");
    m_shadingChange = makeTex(hw, hh, Format::R8_UNORM, 1, true, ResourceStates::UnorderedAccess, "Fsr3ShadingChange");
    m_farthestDepth = makeTex(rw, rh, Format::R16_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3FarthestDepth");
    m_lumaInstability = makeTex(rw, rh, Format::R16_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3LumaInstability");
    m_farthestDepthMip1 = makeTex(hw, hh, Format::R16_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3FarthestDepthMip1");
    m_dilatedDepth = makeTex(rw, rh, Format::R32_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3DilatedDepth");
    m_dilatedMotionVectors = makeTex(rw, rh, Format::RG16_FLOAT, 1, true, ResourceStates::UnorderedAccess, "Fsr3DilatedMV");
    m_reconstructedPrevNearestDepth = makeTex(rw, rh, Format::R32_UINT, 1, true, ResourceStates::UnorderedAccess, "Fsr3ReconstructedPrevDepth");

    m_lanczosLut = makeTex(128, 1, Format::R16_SNORM, 1, false, ResourceStates::ShaderResource, "Fsr3LanczosLut");
    m_defaultReactivity = makeTex(1, 1, Format::R8_UNORM, 1, false, ResourceStates::ShaderResource, "Fsr3DefaultReactivity");
    m_defaultExposure = makeTex(1, 1, Format::RG32_FLOAT, 1, false, ResourceStates::ShaderResource, "Fsr3DefaultExposure");
}

void Fsr3UpscalerPass::CreatePipelines()
{
    auto srv = [](uint32_t slot) { return BindingLayoutItem::Texture_SRV(slot); };
    auto uav = [](uint32_t slot) { return BindingLayoutItem::Texture_UAV(slot); };
    auto cb = [](uint32_t slot) { return BindingLayoutItem::VolatileConstantBuffer(slot); };
    auto samp = [](uint32_t slot) { return BindingLayoutItem::Sampler(slot); };

    std::vector<BindingLayoutItem> layouts[PassCount];

    layouts[PassPrepareInputs] = { cb(0), srv(0), srv(1), srv(2), uav(0), uav(1), uav(2), uav(3), uav(4), samp(0), samp(1) };
    layouts[PassLumaPyramid] = { cb(0), cb(1), srv(0), srv(1), uav(0), uav(1), uav(2), uav(3), uav(4), uav(5), uav(6), uav(7), uav(8), samp(0), samp(1) };
    layouts[PassShadingChangePyramid] = { cb(0), cb(1), srv(0), srv(1), srv(2), srv(3), uav(0), uav(1), uav(2), uav(3), uav(4), uav(5), uav(6), samp(0), samp(1) };
    layouts[PassShadingChange] = { cb(0), srv(0), uav(0), samp(0), samp(1) };
    layouts[PassPrepareReactivity] = { cb(0), srv(0), srv(1), srv(2), srv(3), srv(4), srv(5), srv(6), srv(7), srv(8), uav(0), uav(1), uav(2), samp(0), samp(1) };
    layouts[PassLumaInstability] = { cb(0), srv(0), srv(1), srv(2), srv(3), srv(4), srv(5), srv(6), uav(0), uav(1), samp(0), samp(1) };
    layouts[PassAccumulate] = { cb(0), srv(0), srv(1), srv(2), srv(3), srv(4), srv(5), srv(6), srv(7), srv(8), uav(0), uav(1), uav(2), samp(0), samp(1) };
    layouts[PassRcas] = { cb(0), cb(1), srv(0), srv(1), uav(0), samp(0), samp(1) };

    for (uint32_t p = 0; p < PassCount; p++)
    {
        BindingLayoutDesc layoutDesc;
        layoutDesc.visibility = ShaderType::Compute;
        layoutDesc.bindings = layouts[p];
        m_bindingLayout[p] = m_device->createBindingLayout(layoutDesc);

        std::string path = m_shaderMount + "/" + g_passNames[p] + ".hlsl";
        ShaderHandle shader = m_shaderFactory->CreateShader(path.c_str(), "CS", nullptr, ShaderType::Compute);
        if (!shader)
        {
            log::error("Fsr3UpscalerPass: failed to load shader %s", path.c_str());
            continue;
        }

        ComputePipelineDesc pipelineDesc;
        pipelineDesc.bindingLayouts = { m_bindingLayout[p] };
        pipelineDesc.CS = shader;
        m_pipeline[p] = m_device->createComputePipeline(pipelineDesc);
    }
}

void Fsr3UpscalerPass::Evaluate(ICommandList* commandList, const EvaluateParameters& params, const engine::PlanarView& view)
{
    if (!m_initialized || !params.inputColor || !params.inputDepth || !params.motionVectors || !params.outputColor)
        return;

    const uint32_t rw = m_init.inputWidth;
    const uint32_t rh = m_init.inputHeight;
    const uint32_t uw = m_init.outputWidth;
    const uint32_t uh = m_init.outputHeight;
    const uint32_t cur = m_historyIndex;
    const uint32_t prev = 1 - cur;

    const bool reset = params.resetHistory || m_firstFrame;

    if (m_firstFrame)
    {
        std::vector<int16_t> lanczos(128);
        for (uint32_t i = 0; i < 128; i++)
        {
            const float x = 2.f * float(i) / 127.f;
            lanczos[i] = int16_t(std::round(lanczos2(x) * 32767.f));
        }
        commandList->writeTexture(m_lanczosLut, 0, 0, lanczos.data(), 128 * sizeof(int16_t));

        const uint8_t zero8 = 0;
        commandList->writeTexture(m_defaultReactivity, 0, 0, &zero8, 1);
        const float zeroExposure[2] = { 0.f, 0.f };
        commandList->writeTexture(m_defaultExposure, 0, 0, zeroExposure, sizeof(zeroExposure));
    }

    if (reset)
    {
        const Color frameInfoInit(-1.f, 1.f, 0.f, 0.f);
        commandList->clearTextureFloat(m_frameInfo, AllSubresources, frameInfoInit);
        for (int i = 0; i < 2; i++)
        {
            commandList->clearTextureFloat(m_accumulation[i], AllSubresources, Color(0.f));
            commandList->clearTextureFloat(m_lumaHistory[i], AllSubresources, Color(0.f));
            commandList->clearTextureFloat(m_internalUpscaled[i], AllSubresources, Color(0.f));
            commandList->clearTextureFloat(m_luma[i], AllSubresources, Color(0.f));
        }
    }

    commandList->clearTextureUInt(m_reconstructedPrevNearestDepth, AllSubresources, 0u);
    commandList->clearTextureUInt(m_spdAtomicCounter, AllSubresources, 0u);

    Constants c{};
    c.renderSize[0] = int32_t(rw); c.renderSize[1] = int32_t(rh);
    c.previousFrameRenderSize[0] = int32_t(rw); c.previousFrameRenderSize[1] = int32_t(rh);
    c.upscaleSize[0] = int32_t(uw); c.upscaleSize[1] = int32_t(uh);
    c.previousFrameUpscaleSize[0] = int32_t(uw); c.previousFrameUpscaleSize[1] = int32_t(uh);
    c.maxRenderSize[0] = int32_t(rw); c.maxRenderSize[1] = int32_t(rh);
    c.maxUpscaleSize[0] = int32_t(uw); c.maxUpscaleSize[1] = int32_t(uh);

    const dm::float2 jitter = view.GetPixelOffset();
    c.previousFrameJitterOffset[0] = m_previousJitter.x;
    c.previousFrameJitterOffset[1] = m_previousJitter.y;
    c.jitterOffset[0] = jitter.x;
    c.jitterOffset[1] = jitter.y;

    const float aspect = float(rw) / float(rh);
    const float tanHalfFovY = std::tan(params.cameraFovY * 0.5f);
    c.deviceToViewDepth[0] = -1e-6f;
    c.deviceToViewDepth[1] = params.cameraNear;
    c.deviceToViewDepth[2] = aspect * tanHalfFovY;
    c.deviceToViewDepth[3] = tanHalfFovY;
    c.tanHalfFOV = tanHalfFovY * aspect;

    c.downscaleFactor[0] = float(rw) / float(uw);
    c.downscaleFactor[1] = float(rh) / float(uh);
    if (params.motionVectorsInUvSpace)
    {
        c.motionVectorScale[0] = 1.f;
        c.motionVectorScale[1] = 1.f;
    }
    else
    {
        c.motionVectorScale[0] = 1.f / float(rw);
        c.motionVectorScale[1] = 1.f / float(rh);
    }
    c.motionVectorJitterCancellation[0] = 0.f;
    c.motionVectorJitterCancellation[1] = 0.f;

    c.deltaTime = std::clamp(params.frameTimeDeltaMs / 1000.f, 0.f, 1.f);
    c.deltaPreExposure = (m_previousPreExposure > 0.f) ? (params.preExposure / m_previousPreExposure) : 1.f;
    c.viewSpaceToMetersFactor = 1.f;
    c.frameIndex = reset ? 0.f : float(m_frameIndex);
    const float jitterPhaseCount = 8.f * (float(uw) / float(rw)) * (float(uw) / float(rw));
    c.jitterPhaseCount = jitterPhaseCount;
    c.velocityFactor = 1.f;
    c.reactivenessScale = 1.f;
    c.shadingChangeScale = 1.f;
    c.accumulationAddedPerFrame = 1.f / 3.f;
    c.minDisocclusionAccumulation = -1.f / 3.f;

    commandList->writeBuffer(m_constantsBuffer, &c, sizeof(c));

    SpdConstants spd{};
    const uint32_t spdDispatchX = (rw - 1) / 64 + 1;
    const uint32_t spdDispatchY = (rh - 1) / 64 + 1;
    spd.mips = std::max(6u, mipCount(rw, rh));
    spd.numWorkGroups = spdDispatchX * spdDispatchY;
    spd.workGroupOffset[0] = 0;
    spd.workGroupOffset[1] = 0;
    spd.renderSize[0] = rw;
    spd.renderSize[1] = rh;
    commandList->writeBuffer(m_spdConstantsBuffer, &spd, sizeof(spd));

    ITexture* exposure = params.exposure ? params.exposure.Get() : m_defaultExposure.Get();
    ITexture* reactive = params.reactiveMask ? params.reactiveMask.Get() : m_defaultReactivity.Get();
    ITexture* transparency = m_defaultReactivity.Get();

    auto mipUav = [&](uint32_t slot, ITexture* tex, uint32_t mip)
    {
        return BindingSetItem::Texture_UAV(slot, tex, Format::UNKNOWN, TextureSubresourceSet(mip, 1, 0, TextureSubresourceSet::AllArraySlices));
    };

    auto dispatch = [&](uint32_t pass, const std::vector<BindingSetItem>& bindings, uint32_t gx, uint32_t gy)
    {
        if (!m_pipeline[pass])
            return;
        BindingSetDesc setDesc;
        setDesc.bindings = bindings;
        BindingSetHandle set = m_device->createBindingSet(setDesc, m_bindingLayout[pass]);
        ComputeState state;
        state.pipeline = m_pipeline[pass];
        state.bindings = { set };
        commandList->setComputeState(state);
        commandList->dispatch(gx, gy, 1);
    };

    const uint32_t rx8 = dm::div_ceil(rw, 8u);
    const uint32_t ry8 = dm::div_ceil(rh, 8u);
    const uint32_t ux8 = dm::div_ceil(uw, 8u);
    const uint32_t uy8 = dm::div_ceil(uh, 8u);

    dispatch(PassPrepareInputs, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::Texture_SRV(0, params.motionVectors),
        BindingSetItem::Texture_SRV(1, params.inputDepth),
        BindingSetItem::Texture_SRV(2, params.inputColor),
        BindingSetItem::Texture_UAV(0, m_dilatedMotionVectors),
        BindingSetItem::Texture_UAV(1, m_dilatedDepth),
        BindingSetItem::Texture_UAV(2, m_reconstructedPrevNearestDepth),
        BindingSetItem::Texture_UAV(3, m_farthestDepth),
        BindingSetItem::Texture_UAV(4, m_luma[cur]),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, rx8, ry8);

    dispatch(PassLumaPyramid, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::ConstantBuffer(1, m_spdConstantsBuffer),
        BindingSetItem::Texture_SRV(0, m_luma[cur]),
        BindingSetItem::Texture_SRV(1, m_farthestDepth),
        BindingSetItem::Texture_UAV(0, m_spdAtomicCounter),
        BindingSetItem::Texture_UAV(1, m_frameInfo),
        mipUav(2, m_spdMips, 0),
        mipUav(3, m_spdMips, 1),
        mipUav(4, m_spdMips, 2),
        mipUav(5, m_spdMips, 3),
        mipUav(6, m_spdMips, 4),
        mipUav(7, m_spdMips, 5),
        BindingSetItem::Texture_UAV(8, m_farthestDepthMip1),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, spdDispatchX, spdDispatchY);

    dispatch(PassShadingChangePyramid, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::ConstantBuffer(1, m_spdConstantsBuffer),
        BindingSetItem::Texture_SRV(0, m_luma[cur]),
        BindingSetItem::Texture_SRV(1, m_luma[prev]),
        BindingSetItem::Texture_SRV(2, m_dilatedMotionVectors),
        BindingSetItem::Texture_SRV(3, exposure),
        BindingSetItem::Texture_UAV(0, m_spdAtomicCounter),
        mipUav(1, m_spdMips, 0),
        mipUav(2, m_spdMips, 1),
        mipUav(3, m_spdMips, 2),
        mipUav(4, m_spdMips, 3),
        mipUav(5, m_spdMips, 4),
        mipUav(6, m_spdMips, 5),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, spdDispatchX, spdDispatchY);

    dispatch(PassShadingChange, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::Texture_SRV(0, m_spdMips),
        BindingSetItem::Texture_UAV(0, m_shadingChange),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, dm::div_ceil(rw, 16u), dm::div_ceil(rh, 16u));

    dispatch(PassPrepareReactivity, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::Texture_SRV(0, m_reconstructedPrevNearestDepth),
        BindingSetItem::Texture_SRV(1, m_dilatedMotionVectors),
        BindingSetItem::Texture_SRV(2, m_dilatedDepth),
        BindingSetItem::Texture_SRV(3, reactive),
        BindingSetItem::Texture_SRV(4, transparency),
        BindingSetItem::Texture_SRV(5, m_accumulation[prev]),
        BindingSetItem::Texture_SRV(6, m_shadingChange),
        BindingSetItem::Texture_SRV(7, m_luma[cur]),
        BindingSetItem::Texture_SRV(8, exposure),
        BindingSetItem::Texture_UAV(0, m_dilatedReactiveMasks),
        BindingSetItem::Texture_UAV(1, m_newLocks),
        BindingSetItem::Texture_UAV(2, m_accumulation[cur]),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, rx8, ry8);

    dispatch(PassLumaInstability, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::Texture_SRV(0, exposure),
        BindingSetItem::Texture_SRV(1, m_dilatedReactiveMasks),
        BindingSetItem::Texture_SRV(2, m_dilatedMotionVectors),
        BindingSetItem::Texture_SRV(3, m_frameInfo),
        BindingSetItem::Texture_SRV(4, m_lumaHistory[prev]),
        BindingSetItem::Texture_SRV(5, m_farthestDepthMip1),
        BindingSetItem::Texture_SRV(6, m_luma[cur]),
        BindingSetItem::Texture_UAV(0, m_lumaHistory[cur]),
        BindingSetItem::Texture_UAV(1, m_lumaInstability),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, rx8, ry8);

    dispatch(PassAccumulate, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::Texture_SRV(0, exposure),
        BindingSetItem::Texture_SRV(1, m_dilatedReactiveMasks),
        BindingSetItem::Texture_SRV(2, m_dilatedMotionVectors),
        BindingSetItem::Texture_SRV(3, m_internalUpscaled[prev]),
        BindingSetItem::Texture_SRV(4, m_lanczosLut),
        BindingSetItem::Texture_SRV(5, m_farthestDepthMip1),
        BindingSetItem::Texture_SRV(6, m_luma[cur]),
        BindingSetItem::Texture_SRV(7, m_lumaInstability),
        BindingSetItem::Texture_SRV(8, params.inputColor),
        BindingSetItem::Texture_UAV(0, m_internalUpscaled[cur]),
        BindingSetItem::Texture_UAV(1, params.outputColor),
        BindingSetItem::Texture_UAV(2, m_newLocks),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, ux8, uy8);

    RcasConstants rcas{};
    const float rcasSharp = std::exp2(-std::clamp(params.sharpness, 0.f, 4.f));
    uint32_t sharpBits;
    std::memcpy(&sharpBits, &rcasSharp, sizeof(sharpBits));
    rcas.rcasConfig[0] = sharpBits;
    rcas.rcasConfig[1] = uint32_t(floatToHalf(rcasSharp)) | (uint32_t(floatToHalf(rcasSharp)) << 16);
    rcas.rcasConfig[2] = 0;
    rcas.rcasConfig[3] = 0;
    commandList->writeBuffer(m_rcasConstantsBuffer, &rcas, sizeof(rcas));

    dispatch(PassRcas, {
        BindingSetItem::ConstantBuffer(0, m_constantsBuffer),
        BindingSetItem::ConstantBuffer(1, m_rcasConstantsBuffer),
        BindingSetItem::Texture_SRV(0, exposure),
        BindingSetItem::Texture_SRV(1, m_internalUpscaled[cur]),
        BindingSetItem::Texture_UAV(0, params.outputColor),
        BindingSetItem::Sampler(0, m_pointClampSampler),
        BindingSetItem::Sampler(1, m_linearClampSampler),
    }, dm::div_ceil(uw, 16u), dm::div_ceil(uh, 16u));

    m_previousJitter = jitter;
    m_previousPreExposure = params.preExposure;
    m_historyIndex = prev;
    m_frameIndex++;
    m_firstFrame = false;
}