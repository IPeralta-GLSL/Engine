#include "NRD.hlsli"

RWTexture2D<float4> u_Color : register(u0);
Texture2D<float> t_AO : register(t0);
Texture2D<float> t_Depth : register(t1);
Texture2D<float4> t_Direct : register(t2);
Texture2D<float> t_Vis : register(t3);
Texture2D<float2> t_DenVis : register(t4);
Texture2D<float4> t_ReblurSpec : register(t5);
Texture2D<float4> t_SpecFactor : register(t6);

cbuffer CompositeConstants : register(b0)
{
    float strength;
    float denVisSqrt;
    float pad1;
    float pad2;
};

[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
    uint width, height;
    u_Color.GetDimensions(width, height);
    if (pixel.x >= width || pixel.y >= height)
        return;

    float depth = t_Depth.Load(int3(pixel, 0));
    float4 color = u_Color[pixel];

    if (depth > 0.0)
    {
        float vis = saturate(t_Vis.Load(int3(pixel, 0)));
        float denVis = saturate(t_DenVis.Load(int3(pixel, 0)).x);
        if (denVisSqrt > 0.5)
            denVis = denVis * denVis;
        float3 direct = t_Direct.Load(int3(pixel, 0)).xyz;

        color.rgb += direct * (denVis - vis);

        float3 specFactor = t_SpecFactor.Load(int3(pixel, 0)).xyz;
        float3 denoisedSpec = REBLUR_BackEnd_UnpackRadianceAndNormHitDist(t_ReblurSpec.Load(int3(pixel, 0))).rgb;
        color.rgb += denoisedSpec * specFactor;

        float ao = saturate(t_AO.Load(int3(pixel, 0)));
        color.rgb *= lerp(1.0, ao, strength);
    }

    u_Color[pixel] = color;
}
