#include "shadow_cb.h"

Texture2D<float> t_Vis : register(t0);
Texture2D<float> t_Depth : register(t1);
Texture2D<float4> t_Normal : register(t2);
RWTexture2D<float> u_Out : register(u0);

ConstantBuffer<ShadowDenoiseConstants> g_Shadow : register(b0);

[numthreads(8, 8, 1)]
void main(uint3 threadId : SV_DispatchThreadID)
{
    uint2 px = threadId.xy;
    uint2 sz = uint2(g_Shadow.texSize.xy);
    if (any(px >= sz))
        return;
    uint w = sz.x, h = sz.y;

    float depth = t_Depth.Load(int3(px, 0));
    if (depth <= 0.0)
    {
        u_Out[px] = 1.0;
        return;
    }

    float3 n = normalize(t_Normal.Load(int3(px, 0)).xyz);
    float sum = t_Vis.Load(int3(px, 0));
    float wsum = 1.0;

    const int R = 3;
    [unroll]
    for (int y = -R; y <= R; y++)
    {
        [unroll]
        for (int x = -R; x <= R; x++)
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
    u_Out[px] = sum / wsum;
}
