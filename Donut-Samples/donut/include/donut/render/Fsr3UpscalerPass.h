#pragma once

#include <memory>
#include <string>
#include <nvrhi/nvrhi.h>
#include <donut/core/math/math.h>

namespace donut::engine
{
    class ShaderFactory;
    class PlanarView;
}

namespace donut::render
{
    class Fsr3UpscalerPass
    {
    public:
        struct InitParameters
        {
            uint32_t inputWidth = 0;
            uint32_t inputHeight = 0;
            uint32_t outputWidth = 0;
            uint32_t outputHeight = 0;
            bool enableSharpening = false;
            float sharpness = 0.2f;
        };

        struct EvaluateParameters
        {
            nvrhi::TextureHandle inputColor;
            nvrhi::TextureHandle inputDepth;
            nvrhi::TextureHandle motionVectors;
            nvrhi::TextureHandle outputColor;
            nvrhi::TextureHandle exposure;
            nvrhi::TextureHandle reactiveMask;

            float frameTimeDeltaMs = 16.6f;
            float preExposure = 1.f;
            float cameraNear = 0.1f;
            float cameraFar = 1000.f;
            float cameraFovY = dm::PI_f * 0.25f;
            bool resetHistory = false;
            bool motionVectorsInUvSpace = false;
            float sharpness = 0.2f;
        };

        Fsr3UpscalerPass(nvrhi::IDevice* device, engine::ShaderFactory& shaderFactory, std::string shaderMount);
        ~Fsr3UpscalerPass();

        void Init(const InitParameters& params);
        void Evaluate(nvrhi::ICommandList* commandList, const EvaluateParameters& params, const engine::PlanarView& view);

        [[nodiscard]] bool IsInitialized() const { return m_initialized; }
        [[nodiscard]] dm::uint2 GetInputSize() const { return dm::uint2(m_init.inputWidth, m_init.inputHeight); }
        [[nodiscard]] dm::uint2 GetOutputSize() const { return dm::uint2(m_init.outputWidth, m_init.outputHeight); }

        static constexpr uint32_t PassCount = 8;

    private:
        struct Constants
        {
            int32_t renderSize[2];
            int32_t previousFrameRenderSize[2];
            int32_t upscaleSize[2];
            int32_t previousFrameUpscaleSize[2];
            int32_t maxRenderSize[2];
            int32_t maxUpscaleSize[2];
            float deviceToViewDepth[4];
            float jitterOffset[2];
            float previousFrameJitterOffset[2];
            float motionVectorScale[2];
            float downscaleFactor[2];
            float motionVectorJitterCancellation[2];
            float tanHalfFOV;
            float jitterPhaseCount;
            float deltaTime;
            float deltaPreExposure;
            float viewSpaceToMetersFactor;
            float frameIndex;
            float velocityFactor;
            float reactivenessScale;
            float shadingChangeScale;
            float accumulationAddedPerFrame;
            float minDisocclusionAccumulation;
        };

        struct SpdConstants
        {
            uint32_t mips;
            uint32_t numWorkGroups;
            uint32_t workGroupOffset[2];
            uint32_t renderSize[2];
        };

        struct RcasConstants
        {
            uint32_t rcasConfig[4];
        };

        void CreateResources();
        void CreatePipelines();
        void DispatchPass(nvrhi::ICommandList* commandList, uint32_t passIndex, uint32_t gridX, uint32_t gridY, uint32_t pingPong);

        nvrhi::DeviceHandle m_device;
        engine::ShaderFactory* m_shaderFactory = nullptr;
        std::string m_shaderMount;

        InitParameters m_init{};
        bool m_initialized = false;
        uint32_t m_frameIndex = 0;
        uint32_t m_historyIndex = 0;
        dm::float2 m_previousJitter = dm::float2(0.f);
        float m_previousPreExposure = 1.f;
        bool m_firstFrame = true;

        nvrhi::BufferHandle m_constantsBuffer;
        nvrhi::BufferHandle m_spdConstantsBuffer;
        nvrhi::BufferHandle m_rcasConstantsBuffer;

        nvrhi::TextureHandle m_internalUpscaled[2];
        nvrhi::TextureHandle m_accumulation[2];
        nvrhi::TextureHandle m_lumaHistory[2];
        nvrhi::TextureHandle m_luma[2];
        nvrhi::TextureHandle m_frameInfo;
        nvrhi::TextureHandle m_newLocks;
        nvrhi::TextureHandle m_spdMips;
        nvrhi::TextureHandle m_spdAtomicCounter;
        nvrhi::TextureHandle m_dilatedReactiveMasks;
        nvrhi::TextureHandle m_shadingChange;
        nvrhi::TextureHandle m_farthestDepth;
        nvrhi::TextureHandle m_lumaInstability;
        nvrhi::TextureHandle m_farthestDepthMip1;
        nvrhi::TextureHandle m_lanczosLut;
        nvrhi::TextureHandle m_defaultReactivity;
        nvrhi::TextureHandle m_defaultExposure;
        nvrhi::TextureHandle m_dilatedDepth;
        nvrhi::TextureHandle m_dilatedMotionVectors;
        nvrhi::TextureHandle m_reconstructedPrevNearestDepth;

        nvrhi::BindingLayoutHandle m_bindingLayout[PassCount];
        nvrhi::ComputePipelineHandle m_pipeline[PassCount];
        nvrhi::SamplerHandle m_pointClampSampler;
        nvrhi::SamplerHandle m_linearClampSampler;
    };
}