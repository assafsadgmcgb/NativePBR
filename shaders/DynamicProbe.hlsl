Texture2D<float4> SceneColor : register(t0);
Texture2D<float> SceneDepth : register(t1);
TextureCube<float4> History : register(t2);
Buffer<float4> CapturedLighting : register(t3);
RWBuffer<float4> LightingOutput : register(u1);
SamplerState LinearClamp : register(s0);
RWTexture2DArray<float4> Output : register(u0);

cbuffer CaptureParameters : register(b0)
{
    uint ResetHistory;
    float Roughness;
};

// Skyrim SE 1.5.97 lighting PerFrame layout. Matrices are stored by row.
cbuffer SkyrimFrame : register(b1)
{
    row_major float4x4 ViewProjection : packoffset(c8);
    row_major float4x4 InverseProjection : packoffset(c36);
    float4 DynamicResolution : packoffset(c43);
};

float3 Direction(uint3 pixel, uint width)
{
    const float2 uv = (float2(pixel.xy) + 0.5) * (2.0 / width) - 1.0;
    switch (pixel.z) {
        case 0: return normalize(float3(1, -uv.y, -uv.x));
        case 1: return normalize(float3(-1, -uv.y, uv.x));
        case 2: return normalize(float3(uv.x, 1, uv.y));
        case 3: return normalize(float3(uv.x, -1, -uv.y));
        case 4: return normalize(float3(uv.x, -uv.y, 1));
        default: return normalize(float3(-uv.x, -uv.y, -1));
    }
}

[numthreads(8, 8, 1)]
void Capture(uint3 pixel : SV_DispatchThreadID)
{
    uint width, height, faces;
    Output.GetDimensions(width, height, faces);
    if (pixel.x >= width || pixel.y >= height) return;
    const float3 ray = Direction(pixel, width);
    float4 prior = 0.0;
    if (ResetHistory == 0) prior = History.SampleLevel(LinearClamp, ray, 0) * 0.96;

    const float4 clip = mul(ViewProjection, float4(ray, 0));
    if (clip.w <= 1e-5 || any(abs(clip.xy) >= clip.w)) {
        Output[pixel] = prior;
        return;
    }
    const float2 ndc = clip.xy / clip.w;
    const float2 viewport = DynamicResolution.xy;
    if (any(viewport <= 0.0) || any(viewport > 1.0)) {
        Output[pixel] = prior;
        return;
    }
    const float2 uv = (ndc * float2(0.5, -0.5) + 0.5) * viewport;
    uint depthWidth, depthHeight;
    SceneDepth.GetDimensions(depthWidth, depthHeight);
    const float depth = SceneDepth.Load(int3(uv * float2(depthWidth, depthHeight), 0));
    const float4 view = mul(InverseProjection, float4(ndc, depth, 1));
    // Avoid capturing the player and nearby foreground into a camera-centered probe.
    if (!isfinite(depth) || !all(isfinite(view)) || abs(view.z) < 96.0 * abs(view.w)) {
        Output[pixel] = prior;
        return;
    }
    const float3 color = SceneColor.SampleLevel(LinearClamp, uv, 0).rgb;
    if (!all(isfinite(color))) {
        Output[pixel] = prior;
        return;
    }
    const float coverage = 1.0 - smoothstep(0.82, 1.0, max(abs(ndc.x), abs(ndc.y)));
    Output[pixel] = lerp(prior, float4(clamp(color, 0.0, 32.0), 1.0), 0.5 * coverage);
}

groupshared float4 LightingSamples[128];

[numthreads(4, 4, 8)]
void Summarize(uint3 samplePosition : SV_GroupThreadID, uint sampleIndex : SV_GroupIndex)
{
    // Sample near-uniform face grids and account for cube texel solid angle.
    const float2 uv = (float2(samplePosition.xy) + 0.5) * 0.5 - 1.0;
    const float solidAngle = pow(1.0 + dot(uv, uv), -1.5);
    float4 captured = 0.0;
    if (samplePosition.z < 6) captured = History.SampleLevel(LinearClamp, Direction(samplePosition, 4), 0);
    // A single emissive texel must not tint the entire inferred environment.
    const float luma = dot(captured.rgb, float3(0.2126, 0.7152, 0.0722));
    captured.rgb *= min(1.0, 4.0 * captured.a / max(luma, 1e-5));
    LightingSamples[sampleIndex] = captured * solidAngle;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 64; stride > 0; stride >>= 1) {
        if (sampleIndex < stride) LightingSamples[sampleIndex] += LightingSamples[sampleIndex + stride];
        GroupMemoryBarrierWithGroupSync();
    }
    if (sampleIndex == 0) {
        const float4 total = LightingSamples[0];
        LightingOutput[0] = float4(total.rgb / max(total.a, 1e-4), saturate(total.a / 16.0));
    }
}

[numthreads(8, 8, 1)]
void Prefilter(uint3 pixel : SV_DispatchThreadID)
{
    uint width, height, faces;
    Output.GetDimensions(width, height, faces);
    if (pixel.x >= width || pixel.y >= height) return;
    const float3 n = Direction(pixel, width);
    const float3 tangent = normalize(cross(abs(n.z) < 0.99 ? float3(0, 0, 1) : float3(0, 1, 0), n));
    const float3 bitangent = cross(n, tangent);
    const float alpha = Roughness * Roughness;
    float4 sum = 0.0;
    float weight = 0.0;
    const uint sampleCount = 32;
    for (uint i = 0; i < sampleCount; ++i) {
        const float u = (i + 0.5) / sampleCount;
        const float z = sqrt((1.0 - u) / (1.0 + (alpha * alpha - 1.0) * u));
        float sine, cosine;
        sincos(reversebits(i) * (6.28318530718 / 4294967296.0), sine, cosine);
        const float3 halfVector = n * z + sqrt(1.0 - z * z) * (tangent * cosine + bitangent * sine);
        const float3 ray = reflect(-n, halfVector);
        const float facing = saturate(dot(n, ray));
        sum += History.SampleLevel(LinearClamp, ray, 0) * facing;
        weight += facing;
    }
    float4 filtered = sum / max(weight, 1e-5);
    // Fill only part of the missing energy, and only for broad reflections.
    // The remainder still comes from the material's authored fallback.
    const float4 estimate = CapturedLighting.Load(0);
    const float inferredCoverage = 0.20 * smoothstep(0.35, 1.0, Roughness) *
        estimate.a * (1.0 - saturate(filtered.a));
    Output[pixel] = filtered + float4(estimate.rgb, 1.0) * inferredCoverage;
}
