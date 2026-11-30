#pragma once

#include <nvrhi/nvrhi.h>
#include <donut/core/log.h>
#include <vector>
#include <unordered_map>
#include <cstring>

#include "nrd/include/NRD.h"

class NrdPass
{
public:
    struct CreateParameters
    {
        nvrhi::IDevice* device = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<nrd::DenoiserDesc> denoisers;
    };

    bool Init(const CreateParameters& params)
    {
        m_Device = params.device;
        m_Width = params.width;
        m_Height = params.height;

        nrd::InstanceCreationDesc instanceDesc = {};
        instanceDesc.denoisers = params.denoisers.data();
        instanceDesc.denoisersNum = uint32_t(params.denoisers.size());
        if (nrd::CreateInstance(instanceDesc, m_Instance) != nrd::Result::SUCCESS)
        {
            donut::log::error("NRD: CreateInstance failed");
            return false;
        }

        const nrd::LibraryDesc* libDesc = nrd::GetLibraryDesc();
        m_SpirvOffsets = libDesc->spirvBindingOffsets;
        m_NormalEncoding = libDesc->normalEncoding;
        m_RoughnessEncoding = libDesc->roughnessEncoding;

        const nrd::InstanceDesc* desc = nrd::GetInstanceDesc(*m_Instance);
        m_EntryPoint = desc->shaderEntryPoint;
        m_ConstantBufferSize = desc->constantBufferMaxDataSize;

        nvrhi::SamplerDesc samplerDesc;
        samplerDesc.setAllFilters(false);
        samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Clamp);
        m_Samplers[uint32_t(nrd::Sampler::NEAREST_CLAMP)] = m_Device->createSampler(samplerDesc);
        samplerDesc.setAllFilters(true);
        m_Samplers[uint32_t(nrd::Sampler::LINEAR_CLAMP)] = m_Device->createSampler(samplerDesc);

        nvrhi::BufferDesc cbDesc;
        cbDesc.byteSize = m_ConstantBufferSize;
        cbDesc.isConstantBuffer = true;
        cbDesc.isVolatile = true;
        cbDesc.maxVersions = 128;
        cbDesc.debugName = "NRDConstants";
        m_ConstantBuffer = m_Device->createBuffer(cbDesc);

        for (uint32_t i = 0; i < desc->permanentPoolSize; i++)
            m_PermanentPool.push_back(CreatePoolTexture(desc->permanentPool[i], "NRD_Permanent"));
        for (uint32_t i = 0; i < desc->transientPoolSize; i++)
            m_TransientPool.push_back(CreatePoolTexture(desc->transientPool[i], "NRD_Transient"));

        for (uint32_t i = 0; i < desc->pipelinesNum; i++)
        {
            const nrd::PipelineDesc& pipeline = desc->pipelines[i];
            if (!pipeline.computeShaderSPIRV.bytecode || !pipeline.computeShaderSPIRV.size)
            {
                donut::log::error("NRD: pipeline %u has no SPIR-V", i);
                return false;
            }

            uint32_t srvNum = 0, uavNum = 0;
            for (uint32_t r = 0; r < pipeline.resourceRangesNum; r++)
            {
                if (pipeline.resourceRanges[r].descriptorType == nrd::DescriptorType::TEXTURE)
                    srvNum = pipeline.resourceRanges[r].descriptorsNum;
                else
                    uavNum = pipeline.resourceRanges[r].descriptorsNum;
            }

            nvrhi::BindingLayoutDesc resourceLayout;
            resourceLayout.visibility = nvrhi::ShaderType::Compute;
            resourceLayout.setRegisterSpaceAndDescriptorSet(desc->resourcesSpaceIndex);
            resourceLayout.bindingOffsets.shaderResource = m_SpirvOffsets.textureOffset;
            resourceLayout.bindingOffsets.unorderedAccess = m_SpirvOffsets.storageTextureAndBufferOffset;
            for (uint32_t s = 0; s < srvNum; s++)
                resourceLayout.bindings.push_back(nvrhi::BindingLayoutItem::Texture_SRV(s));
            for (uint32_t u = 0; u < uavNum; u++)
                resourceLayout.bindings.push_back(nvrhi::BindingLayoutItem::Texture_UAV(u));

            nvrhi::BindingLayoutDesc constantLayout;
            constantLayout.visibility = nvrhi::ShaderType::Compute;
            constantLayout.setRegisterSpaceAndDescriptorSet(desc->constantBufferAndSamplersSpaceIndex);
            constantLayout.bindingOffsets.constantBuffer = m_SpirvOffsets.constantBufferOffset;
            constantLayout.bindingOffsets.sampler = m_SpirvOffsets.samplerOffset;
            constantLayout.bindings.push_back(nvrhi::BindingLayoutItem::VolatileConstantBuffer(desc->constantBufferRegisterIndex));
            for (uint32_t s = 0; s < desc->samplersNum; s++)
                constantLayout.bindings.push_back(nvrhi::BindingLayoutItem::Sampler(desc->samplersBaseRegisterIndex + s));

            PipelineInfo info;
            info.srvNum = srvNum;
            info.uavNum = uavNum;
            info.resourceLayout = m_Device->createBindingLayout(resourceLayout);
            info.constantLayout = m_Device->createBindingLayout(constantLayout);

            nvrhi::ComputePipelineDesc pipelineDesc;
            pipelineDesc.bindingLayouts = { info.resourceLayout, info.constantLayout };
            nvrhi::ShaderDesc shaderDesc;
            shaderDesc.shaderType = nvrhi::ShaderType::Compute;
            shaderDesc.entryName = m_EntryPoint;
            shaderDesc.debugName = pipeline.shaderIdentifier;
            pipelineDesc.CS = m_Device->createShader(shaderDesc, pipeline.computeShaderSPIRV.bytecode, size_t(pipeline.computeShaderSPIRV.size));
            info.pipeline = m_Device->createComputePipeline(pipelineDesc);
            if (!info.pipeline)
            {
                donut::log::error("NRD: createComputePipeline failed for %s", pipeline.shaderIdentifier);
                return false;
            }
            m_Pipelines.push_back(info);
        }

        return true;
    }

    void Destroy()
    {
        if (m_Instance)
        {
            nrd::DestroyInstance(*m_Instance);
            m_Instance = nullptr;
        }
        m_Pipelines.clear();
        m_PermanentPool.clear();
        m_TransientPool.clear();
        m_Resources.clear();
    }

    ~NrdPass() { Destroy(); }

    void SetResource(nrd::ResourceType type, nvrhi::ITexture* texture)
    {
        m_Resources[type] = texture;
    }

    nvrhi::ITexture* GetPermanentTexture(uint32_t index) const { return m_PermanentPool[index]; }

    bool Render(nvrhi::ICommandList* commandList, const nrd::CommonSettings& commonSettings,
        const std::vector<std::pair<nrd::Identifier, const void*>>& denoiserSettings,
        const std::vector<nrd::Identifier>& identifiers)
    {
        if (!m_Instance)
            return false;

        if (nrd::SetCommonSettings(*m_Instance, commonSettings) != nrd::Result::SUCCESS)
            return false;
        for (const auto& [id, settings] : denoiserSettings)
        {
            if (settings && nrd::SetDenoiserSettings(*m_Instance, id, settings) != nrd::Result::SUCCESS)
                return false;
        }

        const nrd::DispatchDesc* dispatches = nullptr;
        uint32_t dispatchNum = 0;
        if (nrd::GetComputeDispatches(*m_Instance, identifiers.data(), uint32_t(identifiers.size()), dispatches, dispatchNum) != nrd::Result::SUCCESS)
            return false;

        for (uint32_t i = 0; i < dispatchNum; i++)
        {
            const nrd::DispatchDesc& dispatch = dispatches[i];
            const PipelineInfo& info = m_Pipelines[dispatch.pipelineIndex];

            if (dispatch.constantBufferData && dispatch.constantBufferDataSize)
                commandList->writeBuffer(m_ConstantBuffer, dispatch.constantBufferData, dispatch.constantBufferDataSize);

            nvrhi::BindingSetDesc resourceSet;
            uint32_t srvSlot = 0, uavSlot = 0;
            for (uint32_t r = 0; r < dispatch.resourcesNum; r++)
            {
                const nrd::ResourceDesc& res = dispatch.resources[r];
                nvrhi::ITexture* texture = ResolveResource(res);
                if (!texture)
                {
                    donut::log::error("NRD: missing resource %s", nrd::GetResourceTypeString(res.type));
                    return false;
                }
                if (res.descriptorType == nrd::DescriptorType::TEXTURE)
                    resourceSet.bindings.push_back(nvrhi::BindingSetItem::Texture_SRV(srvSlot++, texture));
                else
                    resourceSet.bindings.push_back(nvrhi::BindingSetItem::Texture_UAV(uavSlot++, texture));
            }

            nvrhi::BindingSetDesc constantSet;
            constantSet.bindings.push_back(nvrhi::BindingSetItem::ConstantBuffer(0, m_ConstantBuffer));
            for (uint32_t s = 0; s < uint32_t(nrd::Sampler::MAX_NUM); s++)
                constantSet.bindings.push_back(nvrhi::BindingSetItem::Sampler(s, m_Samplers[s]));

            nvrhi::BindingSetHandle resourceBindingSet = m_Device->createBindingSet(resourceSet, info.resourceLayout);
            nvrhi::BindingSetHandle constantBindingSet = m_Device->createBindingSet(constantSet, info.constantLayout);

            nvrhi::ComputeState state;
            state.pipeline = info.pipeline;
            state.bindings = { resourceBindingSet, constantBindingSet };
            commandList->setComputeState(state);
            commandList->dispatch(dispatch.gridWidth, dispatch.gridHeight, 1);
        }

        return true;
    }

private:
    struct PipelineInfo
    {
        nvrhi::ComputePipelineHandle pipeline;
        nvrhi::BindingLayoutHandle resourceLayout;
        nvrhi::BindingLayoutHandle constantLayout;
        uint32_t srvNum = 0;
        uint32_t uavNum = 0;
    };

    static nvrhi::Format ConvertFormat(nrd::Format format)
    {
        switch (format)
        {
        case nrd::Format::R8_UNORM: return nvrhi::Format::R8_UNORM;
        case nrd::Format::R8_SNORM: return nvrhi::Format::R8_SNORM;
        case nrd::Format::R8_UINT: return nvrhi::Format::R8_UINT;
        case nrd::Format::RG8_UNORM: return nvrhi::Format::RG8_UNORM;
        case nrd::Format::RGBA8_UNORM: return nvrhi::Format::RGBA8_UNORM;
        case nrd::Format::RGBA8_SNORM: return nvrhi::Format::RGBA8_SNORM;
        case nrd::Format::RGBA8_UINT: return nvrhi::Format::RGBA8_UINT;
        case nrd::Format::RGBA8_SRGB: return nvrhi::Format::SRGBA8_UNORM;
        case nrd::Format::R16_UNORM: return nvrhi::Format::R16_UNORM;
        case nrd::Format::R16_SNORM: return nvrhi::Format::R16_SNORM;
        case nrd::Format::R16_UINT: return nvrhi::Format::R16_UINT;
        case nrd::Format::R16_SFLOAT: return nvrhi::Format::R16_FLOAT;
        case nrd::Format::RG16_UNORM: return nvrhi::Format::RG16_UNORM;
        case nrd::Format::RG16_SNORM: return nvrhi::Format::RG16_SNORM;
        case nrd::Format::RG16_SFLOAT: return nvrhi::Format::RG16_FLOAT;
        case nrd::Format::RGBA16_UNORM: return nvrhi::Format::RGBA16_UNORM;
        case nrd::Format::RGBA16_SNORM: return nvrhi::Format::RGBA16_SNORM;
        case nrd::Format::RGBA16_UINT: return nvrhi::Format::RGBA16_UINT;
        case nrd::Format::RGBA16_SFLOAT: return nvrhi::Format::RGBA16_FLOAT;
        case nrd::Format::R32_UINT: return nvrhi::Format::R32_UINT;
        case nrd::Format::R32_SFLOAT: return nvrhi::Format::R32_FLOAT;
        case nrd::Format::RG32_UINT: return nvrhi::Format::RG32_UINT;
        case nrd::Format::RG32_SFLOAT: return nvrhi::Format::RG32_FLOAT;
        case nrd::Format::RGBA32_UINT: return nvrhi::Format::RGBA32_UINT;
        case nrd::Format::RGBA32_SFLOAT: return nvrhi::Format::RGBA32_FLOAT;
        case nrd::Format::R10_G10_B10_A2_UNORM: return nvrhi::Format::R10G10B10A2_UNORM;
        case nrd::Format::R11_G11_B10_UFLOAT: return nvrhi::Format::R11G11B10_FLOAT;
        default: return nvrhi::Format::UNKNOWN;
        }
    }

    nvrhi::TextureHandle CreatePoolTexture(const nrd::TextureDesc& desc, const char* name)
    {
        uint32_t w = (m_Width + desc.downsampleFactor - 1) / desc.downsampleFactor;
        uint32_t h = (m_Height + desc.downsampleFactor - 1) / desc.downsampleFactor;
        nvrhi::TextureDesc textureDesc;
        textureDesc.width = w;
        textureDesc.height = h;
        textureDesc.format = ConvertFormat(desc.format);
        textureDesc.isUAV = true;
        textureDesc.isRenderTarget = true;
        textureDesc.initialState = nvrhi::ResourceStates::UnorderedAccess;
        textureDesc.keepInitialState = true;
        textureDesc.debugName = name;
        return m_Device->createTexture(textureDesc);
    }

    nvrhi::ITexture* ResolveResource(const nrd::ResourceDesc& res)
    {
        if (res.type == nrd::ResourceType::PERMANENT_POOL)
            return m_PermanentPool[res.indexInPool];
        if (res.type == nrd::ResourceType::TRANSIENT_POOL)
            return m_TransientPool[res.indexInPool];
        auto it = m_Resources.find(res.type);
        return it != m_Resources.end() ? it->second.Get() : nullptr;
    }

    nvrhi::IDevice* m_Device = nullptr;
    nrd::Instance* m_Instance = nullptr;
    uint32_t m_Width = 0, m_Height = 0;
    uint32_t m_ConstantBufferSize = 0;
    std::string m_EntryPoint;
    nrd::SPIRVBindingOffsets m_SpirvOffsets = {};
    nrd::NormalEncoding m_NormalEncoding = {};
    nrd::RoughnessEncoding m_RoughnessEncoding = {};
    nvrhi::SamplerHandle m_Samplers[size_t(nrd::Sampler::MAX_NUM)];
    nvrhi::BufferHandle m_ConstantBuffer;
    std::vector<PipelineInfo> m_Pipelines;
    std::vector<nvrhi::TextureHandle> m_PermanentPool;
    std::vector<nvrhi::TextureHandle> m_TransientPool;
    std::unordered_map<nrd::ResourceType, nvrhi::TextureHandle> m_Resources;
};
