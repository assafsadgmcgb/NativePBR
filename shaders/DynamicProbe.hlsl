Texture2D<float4> SceneColor : register(t0);
Texture2D<float> SceneDepth : register(t1);
TextureCube<float4> History : register(t2);
Buffer<float4> CapturedLighting : register(t3);
RWBuffer<float4> LightingOutput : register(u1);
Buffer<float4> HistoryOrigin : register(t4);
TextureCube<float> HistoryDistance : register(t5);
SamplerState LinearClamp : register(s0);
SamplerState PointClamp : register(s1);
RWTexture2DArray<float> OutputDistance : register(u2);
RWBuffer<float4> OutputOrigin : register(u3);
RWTexture2DArray<float4> Output : register(u0);

cbuffer CaptureParameters : register(b0)
{
    uint ResetHistory;
    float Roughness;
    float HistoryRetention;
    float DisableReprojection;
};

// Skyrim SE 1.5.97 lighting PerFrame layout. Matrices are stored by row.
cbuffer SkyrimFrame : register(b1)
{
    row_major float4x4 ViewProjection : packoffset(c8);
    row_major float4x4 InverseView : packoffset(c28);
    row_major float4x4 InverseProjection : packoffset(c36);
    float4 CurrentPosAdjust : packoffset(c40);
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

float4 ReprojectHistory(float3 ray, float3 cameraOrigin, out float distance)
{
    distance = 0.0;
    if (ResetHistory != 0) return 0.0;
    if (DisableReprojection != 0.0)
        return History.SampleLevel(LinearClamp, ray, 0) * saturate(HistoryRetention);

    const float4 previousOrigin = HistoryOrigin.Load(0);
    const float3 shift = cameraOrigin - previousOrigin.xyz;
    if (previousOrigin.w == 0.0 || !all(isfinite(shift)) || dot(shift, shift) >= 512.0 * 512.0) return 0.0;

    const float sameRayDistance = HistoryDistance.SampleLevel(PointClamp, ray, 0);
    // Zero means no finite hit. Sky and missing history stay in their original direction.
    if (sameRayDistance <= 0.0) return History.SampleLevel(LinearClamp, ray, 0) * saturate(HistoryRetention);

    if (dot(shift, shift) <= 1e-6) {
        distance = sameRayDistance;
        return History.SampleLevel(LinearClamp, ray, 0) * saturate(HistoryRetention);
    }
    const float3 previousHit = ray * sameRayDistance + shift;
    const float previousHitLengthSquared = dot(previousHit, previousHit);
    if (previousHitLengthSquared <= 1e-6) return 0.0;
    const float3 previousRay = previousHit * rsqrt(previousHitLengthSquared);
    const float oldDistance = HistoryDistance.SampleLevel(PointClamp, previousRay, 0);
    if (oldDistance <= 0.0) return 0.0;

    const float3 currentHit = previousRay * oldDistance - shift;
    const float alongRay = dot(currentHit, ray);
    const float3 offRay = currentHit - ray * alongRay;
    // Reject history that moved by more than roughly a cube texel or is behind us.
    if (alongRay <= 0.0 || dot(offRay, offRay) > alongRay * alongRay * 0.0016) return 0.0;
    distance = alongRay;
    return History.SampleLevel(PointClamp, previousRay, 0) * saturate(HistoryRetention);
}

[numthreads(8, 8, 1)]
void Capture(uint3 pixel : SV_DispatchThreadID)
{
    uint width, height, faces;
    Output.GetDimensions(width, height, faces);
    if (pixel.x >= width || pixel.y >= height) return;
    const float3 ray = Direction(pixel, width);
    const float3 cameraOrigin = CurrentPosAdjust.xyz + mul(InverseView, float4(0.0, 0.0, 0.0, 1.0)).xyz;
    const bool haveOrigin = all(isfinite(cameraOrigin));
    if (all(pixel == 0)) OutputOrigin[0] = haveOrigin ? float4(cameraOrigin, 1.0) : 0.0;
    float priorDistance = 0.0;
    float4 prior = 0.0;
    if (haveOrigin) prior = ReprojectHistory(ray, cameraOrigin, priorDistance);
    OutputDistance[pixel] = priorDistance;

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
    uint colorWidth, colorHeight;
    SceneColor.GetDimensions(colorWidth, colorHeight);
    const uint2 colorPixel = min(uint2(uv * float2(colorWidth, colorHeight)), uint2(colorWidth, colorHeight) - 1);
    // Reject foreground using point depth, then fetch radiance without
    // bilinear blending across the silhouette of excluded geometry.
    const float3 color = SceneColor.Load(int3(colorPixel, 0)).rgb;
    if (!all(isfinite(color))) {
        Output[pixel] = prior;
        return;
    }
    const float coverage = 1.0 - smoothstep(0.82, 1.0, max(abs(ndc.x), abs(ndc.y)));
    // Very distant hits behave as sky. Reject a reprojected hit across a visible depth discontinuity.
    const float hitDistance = length(view.xyz) / max(abs(view.w), 1e-6);
    const float finiteDistance = hitDistance < 65536.0 ? hitDistance : 0.0;
    if (coverage > 0.0) {
        const bool differentDepth = priorDistance > 0.0 && finiteDistance > 0.0 ?
            abs(priorDistance - finiteDistance) > max(48.0, 0.12 * finiteDistance) :
            (priorDistance > 0.0) != (finiteDistance > 0.0);
        if (differentDepth) prior *= 1.0 - coverage;
        OutputDistance[pixel] = finiteDistance;
    }
    Output[pixel] = lerp(prior, float4(clamp(color, 0.0, 32.0), 1.0), 0.5 * coverage);
}

groupshared float4 LightingSamples[128];
groupshared float SampleSolidAngles[128];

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
    SampleSolidAngles[sampleIndex] = samplePosition.z < 6 ? solidAngle : 0.0;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 64; stride > 0; stride >>= 1) {
        if (sampleIndex < stride) {
            LightingSamples[sampleIndex] += LightingSamples[sampleIndex + stride];
            SampleSolidAngles[sampleIndex] += SampleSolidAngles[sampleIndex + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (sampleIndex == 0) {
        const float4 total = LightingSamples[0];
        LightingOutput[0] = float4(total.rgb / max(total.a, 1e-4), saturate(total.a / SampleSolidAngles[0]));
    }
}

float4 IntegrateGgx(uint3 pixel, uint width)
{
    const float3 n = Direction(pixel, width);
    const float3 tangent = normalize(cross(abs(n.z) < 0.99 ? float3(0, 0, 1) : float3(0, 1, 0), n));
    const float3 bitangent = cross(n, tangent);
    const float alpha = Roughness * Roughness;
    float4 sum = 0.0;
    float weight = 0.0;
    const uint sampleCount = 32;
    uint sourceWidth, sourceHeight, sourceLevels;
    History.GetDimensions(0, sourceWidth, sourceHeight, sourceLevels);
    const float sourceTexelAngle = 12.56637061436 / (6.0 * sourceWidth * sourceHeight);
    for (uint i = 0; i < sampleCount; ++i) {
        const float u = (i + 0.5) / sampleCount;
        const float z = sqrt((1.0 - u) / (1.0 + (alpha * alpha - 1.0) * u));
        float sine, cosine;
        sincos(reversebits(i) * (6.28318530718 / 4294967296.0), sine, cosine);
        const float3 halfVector = n * z + sqrt(1.0 - z * z) * (tangent * cosine + bitangent * sine);
        const float3 ray = reflect(-n, halfVector);
        const float facing = saturate(dot(n, ray));
        // GGX half-vector sampling with V=N has a reflection-direction PDF of D/4.
        const float denom = (1.0 - z * z) + z * z * alpha * alpha;
        const float pdf = (0.25 / 3.14159265359) * alpha * alpha / (denom * denom);
        const float sampleAngle = rcp(max(1e-6, sampleCount * pdf));
        const float lod = clamp(0.5 * log2(sampleAngle / sourceTexelAngle), 0.0, float(sourceLevels - 1));
        sum += History.SampleLevel(LinearClamp, ray, lod) * facing;
        weight += facing;
    }
    return sum / max(weight, 1e-5);
}

[numthreads(8, 8, 1)]
void EnbGgx(uint3 pixel : SV_DispatchThreadID)
{
    uint width, height, faces;
    Output.GetDimensions(width, height, faces);
    if (pixel.x >= width || pixel.y >= height) return;
    Output[pixel] = float4(IntegrateGgx(pixel,width).rgb,1.0);
}

[numthreads(8, 8, 1)]
void Prefilter(uint3 pixel : SV_DispatchThreadID)
{
    uint width, height, faces;
    Output.GetDimensions(width, height, faces);
    if (pixel.x >= width || pixel.y >= height) return;
    float4 filtered = IntegrateGgx(pixel,width);
    // Fill only part of the missing energy, and only for broad reflections.
    // The remainder still comes from the material's authored fallback.
    const float4 estimate = CapturedLighting.Load(0);
    const float inferredCoverage = 0.20 * smoothstep(0.35, 1.0, Roughness) *
        estimate.a * (1.0 - saturate(filtered.a));
    Output[pixel] = filtered + float4(estimate.rgb, 1.0) * inferredCoverage;
}
