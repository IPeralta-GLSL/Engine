Texture2D<float> t_LinearDepth : register(t0);
RWTexture2D<float> u_DeviceDepth : register(u0);

[numthreads(8, 8, 1)]
void main(uint2 pixelPosition : SV_DispatchThreadID)
{
    uint width, height;
    t_LinearDepth.GetDimensions(width, height);
    if (any(pixelPosition >= uint2(width, height)))
        return;

    float viewZ = t_LinearDepth[pixelPosition];
    u_DeviceDepth[pixelPosition] = viewZ > 0.0 ? 0.1 / viewZ : 0.0;
}