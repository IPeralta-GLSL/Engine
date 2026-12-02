#include "NRD.hlsli"

RWTexture2D<float4> u_Color : register(u0);
Texture2D<float> t_AO : register(t0);
Texture2D<float> t_Depth : register(t1);
Texture2D<float4> t_Direct : register(t2);
Texture2D<float> t_Vis : register(t3);
Texture2D<float2> t_DenVis : register(t4);
Texture2D<float4> t_ReblurSpec : register(t5);
Texture2D<float4> t_SpecFactor : register(t6);
Texture2D<float4> t_Normal : register(t7);

float BilateralVis(uint2 px, float depth, float3 n, uint w, uint h)
{
    float sum = t_Vis.Load(int3(px, 0));
    float wsum = 1.0;
    [unroll]
    for (int y = -3; y <= 3; y++)
    {
        [unroll]
        for (int x = -3; x <= 3; x++)
        {
            if (x == 0 && y == 0)
                continue;
            int2 q = int2(px) + int2(x, y);
            if (any(q < int2(0, 0)) || any(q >= int2(w, h)))
                continue;
            float d = t_Depth.Load(int3(q, 0));
            if (d <= 0.0)
                continue;
            float3 nn = normalize(t_Normal.Load(int3(q, 0)).xyz);
            float dw = exp(-abs(d - depth) / (0.02 * depth + 1e-4));
            float nw = pow(saturate(dot(n, nn)), 8.0);
            float gw = exp(-float(x * x + y * y) / 18.0);
            float wt = gw * dw * nw;
            sum += wt * t_Vis.Load(int3(q, 0));
            wsum += wt;
        }
    }
    return sum / wsum;
}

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
        float denVis;
        if (denVisSqrt > 0.5)
        {
            denVis = saturate(t_DenVis.Load(int3(pixel, 0)).x);
            denVis = denVis * denVis;
        }
        else
        {
            float3 nrm = normalize(t_Normal.Load(int3(pixel, 0)).xyz);
            denVis = BilateralVis(pixel, depth, nrm, width, height);
        }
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
