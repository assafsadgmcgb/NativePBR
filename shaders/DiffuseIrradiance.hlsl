#include "NativePBR.hlsli"

TextureCube<float4> Environment : register(t0);
SamplerState PointSampler : register(s0);
RWTexture2DArray<float4> Irradiance : register(u0);

static const float3 LuminanceWeights = float3(0.2126, 0.7152, 0.0722);
groupshared float environmentLuminance;

float3 CubeDirection(uint face, float2 uv)
{
    switch (face) {
        case 0: return float3(1, -uv.y, -uv.x);
        case 1: return float3(-1, -uv.y, uv.x);
        case 2: return float3(uv.x, 1, uv.y);
        case 3: return float3(uv.x, -1, -uv.y);
        case 4: return float3(uv.x, -uv.y, 1);
        default: return float3(-uv.x, -uv.y, -1);
    }
}

void Convolve(uint face, uint2 pixel, bool decode)
{
    // Estimate a shared exposure from the full sphere instead of normalizing
    // each output texel. Gray cubemaps retain their directional lighting.
    if (all(pixel == 0)) {
        const uint sampleCount = 64;
        float sum = 0;
        [loop] for (uint i = 0; i < sampleCount; ++i) {
            const float z = 1.0 - 2.0 * (i + 0.5) / sampleCount;
            const float angle = float(reversebits(i)) * (2.0 * PbrPi / 4294967296.0);
            float sine, cosine;
            sincos(angle, sine, cosine);
            const float3 ray = float3(sqrt(1.0 - z * z) * float2(cosine, sine), z);
            float3 rgb = Environment.SampleLevel(PointSampler, ray, 0).rgb;
            if (decode) rgb = PbrDecodeSrgb(rgb);
            sum += dot(max(0.0, rgb), LuminanceWeights);
        }
        environmentLuminance = sum / sampleCount;
    }
    GroupMemoryBarrierWithGroupSync();

    const float2 uv = (float2(pixel) + 0.5) * 0.25 - 1.0;
    const float3 normal = normalize(CubeDirection(face, uv));
    const float3 up = abs(normal.z) < 0.99 ? float3(0, 0, 1) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(up, normal));
    const float3 bitangent = cross(normal, tangent);
    const uint sampleCount = 128;
    float3 sum = 0;
    [loop] for (uint i = 0; i < sampleCount; ++i) {
        // Cosine-weighted hemisphere. The average estimates irradiance / pi.
        const float r2 = (i + 0.5) / sampleCount;
        const float angle = float(reversebits(i)) * (2.0 * PbrPi / 4294967296.0);
        float sine, cosine;
        sincos(angle, sine, cosine);
        const float3 ray = sqrt(r2) * (cosine * tangent + sine * bitangent)
            + sqrt(1.0 - r2) * normal;
        float3 rgb = Environment.SampleLevel(PointSampler, ray, 0).rgb;
        if (decode) rgb = PbrDecodeSrgb(rgb);
        sum += max(0.0, rgb);
    }
    const float3 diffuse = sum / sampleCount;
    // Bound bright directions and saturated channels in uncalibrated art.
    const float peak = max(diffuse.r, max(diffuse.g, diffuse.b));
    const float scale = max(max(0.08, environmentLuminance),
        max(dot(diffuse, LuminanceWeights) / 1.5, peak * 0.5));
    Irradiance[uint3(pixel, face)] = float4(diffuse / scale, min(environmentLuminance, 65504.0));
}

[numthreads(8, 8, 1)]
void Linear(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    Convolve(group.z, thread.xy, false);
}

[numthreads(8, 8, 1)]
void DecodeSrgb(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID)
{
    Convolve(group.z, thread.xy, true);
}
