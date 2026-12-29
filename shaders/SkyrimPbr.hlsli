#include "../../shaders/Lamplighter131.hlsli"
#include "../../shaders/EnbField80.hlsli"
#include "../../shaders/Hybrid99.hlsli"
#include "../../shaders/Trace99.hlsli"
#if defined(NATIVEPBR_BASIC)
static const bool PbrAdvancedFeatures = false;
#else
static const bool PbrAdvancedFeatures = true;
#endif

TextureCube<float4> NativePbrGgx : register(t106);
TextureCube<float4> NativePbrRoomReflection[4] : register(t107);
TextureCube<float> NativePbrProbeHitDistance : register(t111);
TextureCube<float4> NativePbrSkyEnvironment : register(t112);
#ifndef NATIVEPBR_BASIC
Texture2D<float4> NativePbrBentNormalMap : register(t113);
#endif
Texture2D<float2> NativePbrBrdfLut : register(t114);
Texture2D<float4> NativePbrEmissiveMap : register(t115);
Texture2D<float4> NativePbrCoatNormalMap : register(t116);
Texture2D<float4> NativePbrCoatColorMap : register(t117);
Texture2D<float4> NativePbrFuzzMap : register(t118);
Buffer<float> NativePbrRainClock : register(t119);
Buffer<uint4> NativePbrMaterialState : register(t122);

Texture2D<float4> NativePbrLiveDiffuse : register(t123);
Texture2D<float4> NativePbrLiveNormal : register(t124);
TextureCube<float4> NativePbrLiveEnvironment : register(t125);
Texture2D<float> NativePbrAdaptation : register(t127);
Texture2D<float4> NativePbrLinearMask : register(t126);
TextureCube<float4> NativePbrLegacyDiffuseIrradiance : register(t121);
TextureCube<float4> NativePbrSceneProbe : register(t120);

static const uint DecodeBaseSrgb = 1;
static const uint LiveDiffuse = 2;
static const uint LiveNormal = 4;
static const uint LiveEnvironment = 8;
static const uint LiveMask = 16;
static const uint LiveEnvScale = 32;
static const uint DisableMask = 64;
static const uint DecodeEnvironment = 128;
static const uint EncodeSceneColor = 256;
static const uint UseSceneEnvironment = 512;
static const uint LiveLighting = 1024;
static const uint LegacyEnvironment = 2048;
static const uint DiffuseProbe = 4096;
static const uint LegacyDiffuseProbe = 8192;
static const uint DynamicProbe = 16384;
static const uint SurfaceLayers = 32768;
static const uint LightingExtension = 65536;
static const uint AdvancedLayers = 131072;
static const uint FuzzTexture = 262144;
static const uint HeightMask = 524288;
static const uint CoatExtension = 1048576;
static const uint CoatColorTexture = 2097152;
static const uint CoatNormalTexture = 4194304;
static const uint ProbeTransition = 8388608;
static const uint EmissiveTexture = 16777216;
static const uint SeparateVertexOcclusion = 33554432;
static const uint DebugViewShift = 26;
static const uint IntegratedDfg = 1u << 30;
static const uint ExtendedSurface = 1u << 31;

bool PbrHasIntegratedDfg(uint flags)
{
    uint width = 0, height = 0;
    [branch] if ((flags & IntegratedDfg) != 0) {
        NativePbrBrdfLut.GetDimensions(width, height);
    }
    return width == 64 && height == 64;
}

float2 PbrMaterialDfg(float NoV, float roughness, bool integrated)
{
    float2 result = PbrEnvironmentDfg(NoV, roughness);
    [branch] if (integrated) {
        // Match Bake-BrdfLut.py and interpolate without relying on the engine sampler.
        const float2 grid = saturate(float2(sqrt(saturate(NoV)), (roughness - 0.045) / 0.955)) * 63.0;
        const int2 lower = min(int2(grid), int2(62, 62));
        const float2 weight = grid - float2(lower);
        const float2 first = lerp(NativePbrBrdfLut.Load(int3(lower, 0)),
            NativePbrBrdfLut.Load(int3(lower + int2(1, 0), 0)), weight.x);
        const float2 second = lerp(NativePbrBrdfLut.Load(int3(lower + int2(0, 1), 0)),
            NativePbrBrdfLut.Load(int3(lower + int2(1, 1), 0)), weight.x);
        result = lerp(first, second, weight.y);
    }
    return result;
}

float2 PbrHeightUV(float2 uv, float3 tangentView)
{
    const float2 uvDx = ddx(uv);
    const float2 uvDy = ddy(uv);
    const float fade = smoothstep(0.12, 0.36, tangentView.z) *
        (1.0 - smoothstep(0.008, 0.025, max(length(uvDx), length(uvDy))));
    float2 result = uv;
    [branch] if (fade > 0.0) {
        const float2 ray = tangentView.xy * (0.018 * fade / max(0.25, tangentView.z));
        const float stepSize = rcp(round(lerp(10.0, 4.0, saturate(tangentView.z))));
        float height = 1.0 - NativePbrLinearMask.SampleGrad(EnvMaskSampler, uv, uvDx, uvDy).a;
        float previous = height;
        float depth = 0.0;
        [loop] for (int layer = 0; layer < 10 && depth < height; ++layer) {
            previous = height - depth;
            depth += stepSize;
            height = 1.0 - NativePbrLinearMask.SampleGrad(EnvMaskSampler, uv - depth * ray, uvDx, uvDy).a;
        }
        const float overshoot = depth - height;
        result = uv - ray * max(0.0, depth - stepSize * saturate(overshoot / max(1e-5, previous + overshoot)));
    }
    return result;
}

float4 SampleEnvironmentMask(float2 uv, uint namedLayout, uint flags, float mipBias)
{
    float4 result;
    [branch] if (namedLayout != 0 || (flags & LiveMask) != 0) {
        result = NativePbrLinearMask.SampleBias(EnvMaskSampler, uv, mipBias);
    } else {
        result = TexEnvMaskSampler.Sample(EnvMaskSampler, uv);
    }
    return result;
}

float4 SampleLiveDiffuse(float2 uv, uint flags)
{
    float4 value;
    [branch] if ((flags & LiveDiffuse) != 0) {
        value = NativePbrLiveDiffuse.Sample(DiffuseSampler, uv);
    } else {
        value = TexDiffuseSampler.Sample(DiffuseSampler, uv);
    }
    return value;
}

float4 SampleLiveNormal(float2 uv, uint flags, float mipBias)
{
    float4 value;
    [branch] if ((flags & LiveNormal) != 0) {
        value = NativePbrLiveNormal.SampleBias(NormalSampler, uv, mipBias);
    } else {
        value = TexNormalSampler.SampleBias(NormalSampler, uv, mipBias);
    }
    [branch] if ((flags & ExtendedSurface) != 0) {
        const float encoding = asfloat(NativePbrMaterialState.Load(13).z);
        [branch] if (encoding > 0.0) {
            const float2 xy = encoding == 2.0 ? clamp(value.xy, -1.0, 1.0) : value.xy * 2.0 - 1.0;
            value.xyz = float3(xy, sqrt(saturate(1.0 - dot(xy, xy)))) * 0.5 + 0.5;
        }
    }
    return value;
}

float3 SampleLiveEnvironment(float3 ray, uint flags)
{
    float3 value;
    [branch] if ((flags & LiveEnvironment) != 0) {
        value = NativePbrLiveEnvironment.Sample(EnvSampler, ray).rgb;
    } else {
        value = TexEnvSampler.Sample(EnvSampler, ray).rgb;
    }
    return value;
}

float3 SamplePbrEnvironment(float3 direction, float lod, bool liveEnvironment)
{
    float3 radiance;
    [branch] if (liveEnvironment) {
        radiance = NativePbrLiveEnvironment.SampleLevel(EnvSampler, direction, lod).rgb;
    } else {
        radiance = TexEnvSampler.SampleLevel(EnvSampler, direction, lod).rgb;
    }
    return radiance;
}

// A deterministic ring around the dominant reflection. The GGX median
// half-angle has tan(theta) = roughness^2. Use the reflected angle,
// bounded for wide lobes. This is a low-cost approximation on regular mips.
float3 PbrEnbFiltered(float3 ray, float roughness, float lod, float3 center, float mode)
{
    // Mips 0..4 use perceptual roughness .2, .4, .6, .8 and 1.
    // Preserve the full resolution mirror lobe and the derivative footprint.
    float3 result = center;
    [branch] if (mode >= 2.0) {
        float mixWeight = smoothstep(0.10, 0.25, roughness);
        [branch] if (mixWeight > 0.0) {
            float mip = clamp(max(roughness * 5.0 - 1.0, lod - 4.0), 0.0, 4.0);
            result = lerp(center, NativePbrGgx.SampleLevel(EnvSampler, ray, mip).rgb, mixWeight);
        }
    } else {
    float alpha = roughness * roughness;
    float spread = min(0.65, 2.0 * alpha);
    float weight = 0.52 * smoothstep(0.14, 0.46, roughness) * saturate(8.0 - lod);

    [branch] if (weight > 0.001) {
    float signZ = ray.z >= 0 ? 1.0 : -1.0;
    float a = -1.0 / (signZ + ray.z);
    float b = ray.x * ray.y * a;
    float3 u = float3(1.0 + signZ * ray.x * ray.x * a, signZ * b, -signZ * ray.x) * spread;
    float3 v = float3(b, signZ + ray.y * ray.y * a, -ray.y) * spread;
    float level = min(8.0, lod + 0.7);
    float3 ring = NativePbrLiveEnvironment.SampleLevel(EnvSampler, ray + u, level).rgb
                + NativePbrLiveEnvironment.SampleLevel(EnvSampler, ray - u, level).rgb
                + NativePbrLiveEnvironment.SampleLevel(EnvSampler, ray + v, level).rgb
                + NativePbrLiveEnvironment.SampleLevel(EnvSampler, ray - v, level).rgb;
    result = lerp(center, ring * 0.25, weight);
    }
    }
    // Reject invalid filtered samples without discarding valid black reflections.
    return all(isfinite(result)) ? result : center;
}

float LiveEnvironmentScale(uint4 state, uint flags)
{
    return (flags & LiveEnvScale) != 0 ? asfloat(state.w) : EnvmapData.x;
}

float LiveEnvironmentMaskPresent(uint flags)
{
    if ((flags & DisableMask) != 0) return 0;
    return (flags & LiveMask) != 0 ? 1 : EnvmapData.y;
}

float3 PbrDirectionalAmbient(float3 direction, float3 constantAmbient)
{
    return max(0.0, mul((float3x3)DirectionalAmbient, direction) + constantAmbient);
}

float3 PbrLegacyReflectionPattern(float3 sampleRadiance, float3 coarseRadiance, float roughness)
{
    const float3 luma = float3(0.2126, 0.7152, 0.0722);
    // Legacy LDR cubes encode a reflection pattern, with no scene exposure.
    // Regularize the normalization near black and retain the scene's tint.
    const float calibrationFloor = 0.02;
    const float3 pattern = (max(0.0, sampleRadiance) + calibrationFloor) /
        (dot(max(0.0, coarseRadiance), luma) + calibrationFloor);
    const float contrast = dot(pattern, luma);
    // Preserve a neutral cube and roll off unusually bright texels.
    const float3 boundedPattern = pattern * (3.0 / (2.0 + contrast));
    const float ambientMix = lerp(0.20, 0.65, roughness * roughness);
    return lerp(boundedPattern, 1.0, ambientMix);
}

float3 PbrCalibrateLegacyReflection(float3 sampleRadiance, float3 coarseRadiance,
    float3 sceneRadiance, float roughness)
{
    return sceneRadiance * PbrLegacyReflectionPattern(sampleRadiance, coarseRadiance, roughness);
}

float PbrLowLightMetalFill(float lightingLuminance, float control)
{
    return (0.045 * control) * (1.0 - smoothstep(0.0, 0.14, lightingLuminance));
}

float PbrSceneProbeLastMip()
{
    uint width, height, levels;
    NativePbrSceneProbe.GetDimensions(0, width, height, levels);
    return float(max(levels, 1u) - 1u);
}

float PbrStaticRoughness(float roughness, float curveOffset)
{
    return curveOffset == 0.0 ? roughness : pow(roughness, 1.0 + curveOffset);
}

float PbrReflectionMip(float roughness, float lastMip, float footprintLod, float bias)
{
    // Both GGX producers bake perceptual roughness = mip / lastMip.
    // For legacy LDR, bias adjusts the authored chain in mip units.
    return clamp(max(saturate(roughness) * lastMip + bias, footprintLod), 0.0, lastMip);
}

float3 PbrBlendSceneReflection(float3 fallback, float3 ray, float roughness, float sceneLuminance,
    float probeWeight, float probeGain, float footprintLod, float lastMip,
    out float confidence, out float relativeMip)
{
    // The cube's mips already contain GGX convolution. Use the mirror ray so
    // an oblique reflection does not drift toward the surface normal.
    const float lod = PbrReflectionMip(roughness, lastMip, footprintLod, 0.0);
    relativeMip = lod / max(lastMip, 1.0);
    const float4 probe = NativePbrSceneProbe.SampleLevel(EnvSampler, ray, lod);
    if(!all(isfinite(probe)) || probe.a<=0){confidence=0;return fallback;}
    const float coverage = saturate(probe.a);
    confidence = smoothstep(0.08, 0.70, coverage) * saturate(probeWeight);
    const float3 capture = max(0.0, probe.rgb) / max(coverage, 1e-4);
    const float luminance = dot(capture, float3(0.2126, 0.7152, 0.0722));
    // Roll off only the brightest captured radiance to preserve local detail
    // without letting bright particles or a window dominate the reflection.
    const float knee = max(0.08, 4.0 * sceneLuminance);
    const float excess = max(0.0, luminance - knee);
    const float bounded = min(luminance, knee) + excess / (1.0 + excess / knee);
    return lerp(fallback, capture * (bounded / max(luminance, 1e-5)) * probeGain, confidence);
}

float PbrMaterialSpecularOcclusion(float NoV, float visibility, float roughness, bool namedMaterial, bool scalarAO,
    float3 bentNormal, float3 reflection)
{
    if (visibility <= 0.0 || visibility >= 1.0) return visibility;
#ifndef NATIVEPBR_BASIC
    [branch] if (any(bentNormal)) {
        // Estimate overlap between an AO visibility cap and the GGX lobe.
        // Cosine-weighted hemisphere visibility is sin² of the cap angle.
        const float aperture = asin(sqrt(visibility));
        const float lobe = atan(max(0.01, 2.0 * roughness * roughness));
        const float separation = acos(clamp(dot(bentNormal, reflection), -1.0, 1.0));
        const float contained = min(1.0, (1.0 - cos(aperture)) / max(1e-6, 1.0 - cos(lobe)));
        const float overlap = contained * (1.0 - smoothstep(abs(aperture - lobe), aperture + lobe, separation));
        // A nearly open hemisphere should transition continuously to unoccluded.
        return lerp(overlap, 1.0, smoothstep(0.875, 1.0, visibility));
    }
#endif
    const float occlusion = PbrSpecularOcclusion(NoV, visibility, roughness);
    if (!namedMaterial || scalarAO) return occlusion;
    // Keep some visibility for broad lobes and fade the scalar approximation near a mirror.
    const float mirrorVisibility = saturate(visibility * 16.0);
    return lerp(mirrorVisibility, max(occlusion, 0.5 * visibility), smoothstep(0.08, 0.35, roughness));
}

float PbrSkyBlocker(float3 ray)
{
    const float hit = NativePbrProbeHitDistance.SampleLevel(EnvSampler, ray, 0);
    // A zero distance means a sky ray or missing history. Only a finite
    // observed blocker may reduce authored sky visibility.
    const float finiteBlocker = smoothstep(48.0, 96.0, hit) *
        (1.0 - smoothstep(4096.0, 8192.0, hit));
    const float coverage = NativePbrSceneProbe.SampleLevel(EnvSampler, ray, 0).a;
    return finiteBlocker * smoothstep(0.08, 0.70, coverage);
}

float PbrSkyVisibility(float3 ray, float roughness, float influence)
{
    float visibility = 1.0;
    [branch] if (influence > 0.0) {
        float blocked = PbrSkyBlocker(ray);
        [branch] if (roughness > 0.25) {
            const float3 axis = abs(ray.z) < 0.95 ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);
            const float3 tangent = PbrNormalizedOrZero(cross(ray, axis)) * (0.65 * roughness * roughness);
            const float edges = 0.5 * (PbrSkyBlocker(ray + tangent) + PbrSkyBlocker(ray - tangent));
            blocked = lerp(blocked, 0.5 * (blocked + edges), smoothstep(0.25, 0.6, roughness));
        }
        visibility -= influence * blocked;
    }
    return visibility;
}

float3 PbrSkyReflection(float3 ray, float roughness, float footprintLod, float weight, float lastMip)
{
    float3 sky = 0.0;
    [branch] if (weight > 0.0) {
        const float mip = PbrReflectionMip(roughness, lastMip, footprintLod, 0.0);
        sky = weight * max(0.0, NativePbrSkyEnvironment.SampleLevel(EnvSampler, ray, mip).rgb);
    }
    return sky;
}

float PbrSkyReflectionWeight(float3 ray, float roughness, float weight, float occlusion)
{
    float result = 0.0;
    [branch] if (weight > 0.0) result = weight * PbrSkyVisibility(ray, roughness, occlusion);
    return result;
}

float3 PbrLocalReflectionDirection(float3 ray, float3 toMin, float3 toMax, float weight)
{
    float3 result = ray;
    [branch] if (weight > 0.0) {
        const float3 faceDistance = lerp(toMin, toMax, step(0.0, ray)) / max(abs(ray), 1e-6);
        const float distance = min(faceDistance.x, min(faceDistance.y, faceDistance.z));
        const float3 hitFromCenter = 0.5 * (toMin - toMax) + distance * ray;
        result = PbrNormalizedOrZero(lerp(PbrNormalizedOrZero(ray), PbrNormalizedOrZero(hitFromCenter), weight));
    }
    return result;
}

float3 PbrBlendRoomReflection(float3 fallback, float3 ray, float3 world, float roughness,
    float alpha, float footprint, float strength, float4 roomWeights, float scale, float fallbackWeight, uint roomData)
{
    float3 sum = 0.0;
    [unroll] for (uint i = 0; i < 4; ++i) {
        const float w = roomWeights[i];
        [branch] if (w > 0.0) {
            const float3 toMin = world - asfloat(NativePbrMaterialState.Load(17 + 2 * i).xyz);
            const float3 toMax = asfloat(NativePbrMaterialState.Load(18 + 2 * i).xyz) - world;
            const float3 projected = PbrLocalReflectionDirection(ray, toMin, toMax, strength * (1.0 - alpha));
            float3 roomSample = NativePbrRoomReflection[i].SampleLevel(EnvSampler, projected,
                PbrReflectionMip(roughness, (float)((roomData >> (4u + i * 5u)) & 31u), footprint, 0.0)).rgb;
            sum += w * (all(isfinite(roomSample)) ? max(0,roomSample) : fallback);
        }
    }
    return fallback * fallbackWeight + sum * scale;
}

float PbrDiagnosticLuminance(float3 color)
{
    const float value = dot(max(0.0, color), float3(0.2126, 0.7152, 0.0722));
    return value / (1.0 + value);
}

float3 PbrSceneColor(float3 linearColor)
{
    // The reconstructed Lighting pass normally writes lighting multiplied by
    // an encoded UNORM albedo. Convert our linear result back to that scene
    // color convention before the preset's own exposure and tone mapping.
    const float3 inputColor = max(0.0, linearColor);
    const float3 low = 12.92 * inputColor;
    const float3 high = 1.055 * pow(inputColor, 1.0 / 2.4) - 0.055;
    // Extend linearly above display white to keep HDR highlights available.
    const float3 hdr = 1.0 + (1.055 / 2.4) * (inputColor - 1.0);
    return lerp(lerp(low, high, step(0.0031308, inputColor)), hdr, step(1.0, inputColor));
}

bool IsNativePbrMask(uint flags)
{
    // The Skyrim environment mask is bound as t5. Compare mip 0 without filtering.
    // Ordinary grayscale legacy masks fail the four independent alpha checks.
    bool isPbr = false;
    // A live ordinary mask uses the standard environment-map branch.
    [branch] if ((flags & (LiveMask | DisableMask)) == 0 && EnvmapData.y >= 0.5) {
        const float first = TexEnvMaskSampler.Load(int3(0, 0, 0)).a;
        [branch] if (abs(first * 255.0 - 80.0) < 0.25) {
            // Out-of-bounds Load returns zero, so a short texture cannot match.
            const float3 marker = float3(TexEnvMaskSampler.Load(int3(1, 0, 0)).a,
                TexEnvMaskSampler.Load(int3(2, 0, 0)).a, TexEnvMaskSampler.Load(int3(3, 0, 0)).a);
            isPbr = all(abs(marker * 255.0 - float3(66, 82, 49)) < 0.25);
        }
    }
    return isPbr;
}

float PbrCellRandom(float2 cell)
{
    const float3 p = frac(float3(cell.xyx) * 0.1031);
    const float3 mixed = p + dot(p, p.yzx + 33.33);
    return frac((mixed.x + mixed.y) * mixed.z);
}

float PbrGlint(float2 uv, float amount, float scale, float coverage)
{
    const float2 grid = uv * scale;
    const float footprint = max(length(ddx(grid)), length(ddy(grid)));
    const float resolved = 1.0 - smoothstep(0.15, 0.8, footprint);
    float result = 0.0;
    [branch] if (resolved > 0.0) {
        const float random = PbrCellRandom(floor(grid));
        const float2 centered = abs(frac(grid) - 0.5);
        const float window = 1.0 - smoothstep(0.15, 0.48, max(centered.x, centered.y));
        result = amount * resolved * window * (step(1.0 - coverage, random) - coverage) *
            min(8.0, 1.0 / coverage);
    }
    return result;
}

float3 PbrRainNormal(float3 N, float3 meshNormal, float3 worldPosition, float flow)
{
    // Project gravity onto the surface. Vertical phase advances downwards.
    const float3 vertical = float3(0.0, 0.0, 1.0);
    const float3 across = cross(vertical, meshNormal);
    const float slope = length(across);
    const float3 side = PbrNormalizedOrZero(across);
    // A stable world-space projection avoids screen-space sliding during camera motion.
    const float lateral = dot(worldPosition.xy, side.xy) * 0.30;
    const float phase = NativePbrRainClock.Load(0);
    const float drop = worldPosition.z * 0.06 + phase + PbrCellRandom(float2(floor(lateral), 0));
    const float footprint = max(length(ddx(worldPosition)), length(ddy(worldPosition)));
    const float resolved = 1.0 - smoothstep(0.4, 2.0, footprint);
    const float lane = frac(lateral) - 0.5;
    const float stream = (1.0 - smoothstep(0.08, 0.19, abs(lane))) *
        smoothstep(0.20, 0.65, cos(2.0 * PbrPi * drop));
    return PbrNormalizedOrZero(N + side * (lane * stream * flow * 0.8 * slope * resolved));
}

float3 PbrRainDrops(float3 N, float3 position, float amount)
{
    const float2 grid = position.xy * 0.20;
    const float footprint = max(length(ddx(grid)), length(ddy(grid)));
    const float resolved = 1.0 - smoothstep(0.12, 0.40, footprint);
    float3 result = N;
    [branch] if (resolved > 0.0 && amount > 0.0) {
        const float2 cell = floor(grid);
        const float random = PbrCellRandom(cell);
        const float2 center = 0.25 + 0.5 * float2(random, PbrCellRandom(cell + 11.0));
        const float life = frac(NativePbrRainClock.Load(0) + random);
        const float2 offset = frac(grid) - center;
        const float radius = length(offset);
        const float ring = (1.0 - smoothstep(0.015, 0.05, abs(radius - (0.04 + 0.17 * life)))) *
            sin(170.0 * (radius - 0.17 * life)) * (1.0 - life);
        result = PbrNormalizedOrZero(N + float3(offset / max(radius, 0.01), 0.0) *
            (0.15 * amount * ring * resolved));
    }
    return result;
}

float3 ShadeSkyrimPbr(float3 baseColor, float3 vertexColor, float3 orm, float3 N, float3 V, float3 position,
    float2 lampScreenPosition, float2 pixelMotion, float3 reflection, float3 vertexNormal, float3 normalDx, float3 normalDy, float2 uv,
    float normalLengthSquared, float4 shadowMask, int lightCount, int shadowCount, float3x3 tangentBasis, float specularMask, uint4 state, uint flags, bool expanded93, inout float ssrCoverage99, float pixelDepth99, float previousClipW99)
{
    float4 sceneTuning = float4(0.0, 1.0, 0.0, 1.0);
    float4 surfaceTuning = float4(0.0, 1.0, 1.0, 1.0);
    float4 extraTuning = 0.0;
    [branch] if ((flags & LiveLighting) != 0) {
        sceneTuning = asfloat(NativePbrMaterialState.Load(1));
        surfaceTuning = asfloat(NativePbrMaterialState.Load(2));
        extraTuning = asfloat(NativePbrMaterialState.Load(3));
    }
    const bool extendedSurface = (flags & ExtendedSurface) != 0;
    const float4 assetTuning = extendedSurface ? asfloat(NativePbrMaterialState.Load(12)) : 0.0;
    const float4 indirectTuning = extendedSurface ? asfloat(NativePbrMaterialState.Load(13)) : 0.0;
    const float4 layerTuning = extendedSurface ? asfloat(NativePbrMaterialState.Load(14)) : 0.0;
    const float4 environmentTuning = extendedSurface ? asfloat(NativePbrMaterialState.Load(15)) : 0.0;
    const uint debugView = assetTuning.w > 0.0 ? (uint)assetTuning.w : (flags >> DebugViewShift) & 15;
    const bool scalarAO = indirectTuning.y > 0.0;
    const float4 surfaceExtension = extendedSurface ? asfloat(NativePbrMaterialState.Load(11)) : float4(0, 0.12, 0, 1);
    const float textureOcclusion = saturate(orm.r);
    const bool namedMaterial = state.y != 0;
    const float vertexVisibility = max(vertexColor.r, max(vertexColor.g, vertexColor.b));
    [branch] if ((flags & SeparateVertexOcclusion) != 0) {
        // Treat the vertex brightness as indirect occlusion while keeping the hue.
        vertexColor = vertexVisibility > 1e-8 ? vertexColor / vertexVisibility : 1.0;
        const float bakedVisibility = lerp(saturate(vertexVisibility), 1.0, extraTuning.y);
        orm.r = namedMaterial ? min(textureOcclusion, bakedVisibility) : textureOcclusion * bakedVisibility;
    } else if (extraTuning.y > 0.0) {
        const float3 tint = vertexVisibility > 0.0 ? vertexColor / max(vertexVisibility, 1e-8) : 1.0;
        vertexColor = lerp(vertexColor, tint, extraTuning.y);
    }
    PbrMaterial material = PbrMaterialFromOrm(baseColor * vertexColor, orm);
    if (debugView == 1) return PbrSceneColor(material.baseColor);
    if (debugView == 2) return saturate(orm.b).xxx;
    material.roughness = saturate(material.roughness * (1.0 + assetTuning.y));
    if (debugView == 3) return material.roughness.xxx;
    if (debugView == 4) return textureOcclusion.xxx;
    if (debugView == 25) return saturate(vertexVisibility).xxx;
    if (debugView == 26) {
        float appliedVertexAO = 1.0;
        if ((flags & SeparateVertexOcclusion) != 0)
            appliedVertexAO = lerp(saturate(vertexVisibility), 1.0, extraTuning.y);
        return appliedVertexAO.xxx;
    }
    float probeDiffuseStrength = 0.0;
    float probeSpecularWeight = 1.0;
    float coatWeight = 0.0;
    float coatRoughness = 0.2;
    float baseF0 = 0.04;
    [branch] if ((flags & LightingExtension) != 0) {
        const float4 tuning = asfloat(NativePbrMaterialState.Load(5));
        probeDiffuseStrength = asfloat(NativePbrMaterialState.Load(4).w);
        probeSpecularWeight = tuning.x;
        baseF0 = tuning.y;
        coatWeight = PbrAdvancedFeatures ? tuning.z : 0.0;
        coatRoughness = max(tuning.w, 0.045);
    }
    const float importedAlpha = indirectTuning.w > 0.0 ? indirectTuning.w - 1.0 : specularMask;
    const float dielectric = assetTuning.x > 0.0 && (state.y & 255u) == 3 ?
        saturate(importedAlpha * (1.0 + assetTuning.z)) : baseF0 * saturate(specularMask);
    const float metallic = saturate(orm.b);
    material.f0 = lerp(dielectric.xxx, material.baseColor, metallic);
    material.diffuseF0 = namedMaterial ? dielectric.xxx : material.f0;
    if (debugView == 8) return PbrSceneColor(material.f0);
    const float microShadowStrength = extraTuning.x;
    material.roughness = clamp(material.roughness + surfaceTuning.x, 0.045, 1.0);
    const float3 meshNormal = PbrNormalizedOrZero(vertexNormal);
    PbrFuzz fuzz = (PbrFuzz)0;
    float glint = 0.0;
    float glintFocus = 25.0;
    float4 detail = float4(192.0, 0.1, 0.25, 1.0);
    float4 lightingDetail = float4(1.0, 1.0, 0.0, 0.0);
    float4 rainDetail = 0.0;
    [branch] if ((flags & AdvancedLayers) != 0) {
        detail = asfloat(NativePbrMaterialState.Load(6));
        lightingDetail = asfloat(NativePbrMaterialState.Load(7));
        rainDetail = asfloat(NativePbrMaterialState.Load(8));
    }
    float sunVisibility = 1.0;
#if defined(SHADOW_DIR)
    sunVisibility = saturate(shadowMask.x);
#endif
    float probeOpacity = 1.0;
    [branch] if ((flags & ProbeTransition) != 0)
        probeOpacity = asfloat(NativePbrMaterialState.Load(10).x);
    const float probeGain = rainDetail.w == 0.0 ? 1.0 : exp2(rainDetail.w);
    const float rainExposure = lerp(1.0, sunVisibility, rainDetail.z);
    const float indirectVisibility = lerp(1.0, 0.35 + 0.65 * sunVisibility, lightingDetail.w);
    float waterCoverage = 0.0;
    float3 waterNormal = N;
    [branch] if (PbrAdvancedFeatures && (flags & SurfaceLayers) != 0) {
        const float3 layers = asfloat(NativePbrMaterialState.Load(4).xyz);
        const float wet = extraTuning.z * rainExposure * lerp(0.35, 1.0, saturate(0.55 + meshNormal.z)) *
            lerp(0.35, 1.0, material.occlusion);
#if defined(NATIVEPBR_DRY)
        const bool layeredWetness = false;
#else
        const bool layeredWetness = layerTuning.z > 0.0;
#endif
        // Keep absorption and the optional outer water highlight independent.
        // Disabled leaves the older roughness-darkening behavior untouched.
        const bool independentWetLayers = namedMaterial && extendedSurface &&
            asfloat(NativePbrMaterialState.Load(26).z) > 0.0;
        const bool preserveSubstrate = independentWetLayers || layeredWetness;
        const bool perturbWetNormal = !independentWetLayers || layeredWetness;
        const float3 dryNormal = N;
        const float3 dryReflection = reflection;
#if !defined(NATIVEPBR_DRY)
        waterCoverage = saturate(wet * layerTuning.z);
#endif
        material.diffuseColor *= lerp(1.0, 0.72,
            wet * (preserveSubstrate ? environmentTuning.y * (1.0 - saturate(orm.b)) : 1.0));
        if (!preserveSubstrate) material.roughness = lerp(material.roughness, min(material.roughness, 0.19), wet);
        const float3 rainPosition = position + CurrentPosAdjust.xyz;
#if defined(DRAW_IN_WORLDSPACE)
        const float upward = smoothstep(0.82, 0.99, meshNormal.z);
        const float puddle = rainDetail.y * upward * wet;
        [branch] if (puddle > 0.0) {
            if (perturbWetNormal) N = PbrNormalizedOrZero(lerp(N, float3(0.0, 0.0, 1.0), puddle));
            if (layeredWetness) waterCoverage = max(waterCoverage, saturate(puddle * layerTuning.z));
            else if (!preserveSubstrate) material.roughness = lerp(material.roughness, min(0.075, material.roughness), puddle);
        }
        [branch] if (perturbWetNormal && rainDetail.x > 0.0)
            N = PbrRainDrops(N, rainPosition, rainDetail.x * upward * rainExposure);
        if (perturbWetNormal && (rainDetail.x > 0.0 || puddle > 0.0)) reflection = reflect(-V, N);
#endif
        [branch] if (perturbWetNormal && extraTuning.w > 0.0) {
            N = PbrRainNormal(N, meshNormal, rainPosition, extraTuning.w * rainExposure);
            reflection = reflect(-V, N);
        }
        if (layeredWetness) {
            waterNormal = N;
            N = dryNormal;
            reflection = dryReflection;
        }
        const float fuzzWeight = layers.x * (1.0 - wet);
        [branch] if (fuzzWeight > 0.0) {
            float4 fuzzColor = float4(material.baseColor, 1.0);
            [branch] if ((flags & FuzzTexture) != 0)
                fuzzColor = NativePbrFuzzMap.Sample(DiffuseSampler, uv);
            const float3 tint = fuzzColor.rgb * ((flags & AdvancedLayers) != 0 ?
                float3(detail.w, lightingDetail.xy) : 1.0.xxx);
            fuzz = PbrPrepareFuzz(fuzzWeight * fuzzColor.a, layers.z, tint, N, V, saturate(dot(N, V)));
        }
        [branch] if (layers.y > 0.0) {
            glint = PbrGlint(uv, layers.y * (1.0 - wet), max(16.0, detail.x), max(0.02, detail.y));
            glintFocus = rcp(0.16 * max(0.05, detail.z));
        }
    }
    float microShadowAperture = 0.0;
    [branch] if (microShadowStrength > 0.0) {
        microShadowAperture = rsqrt(1.0000001 - textureOcclusion);
    }
    // Baked visibility can contain fully black texels. Keep a small indirect
    // contribution in the deepest cavities when the scene provides light.
    [branch] if (debugView == 27) {
        const float NoL = saturate(dot(N, PbrNormalizedOrZero(DirLightDirection.xyz)));
        const float micro = lerp(1.0, saturate((NoL + 0.1) * microShadowAperture), microShadowStrength);
        return micro.xxx;
    }
    const float missingVisibility = 1.0 - material.occlusion;
    const float indirectAO = namedMaterial && !scalarAO ?
        material.occlusion + surfaceExtension.y * missingVisibility * missingVisibility : material.occlusion;
    const float specularAO = saturate(lerp(1.0, indirectAO, surfaceTuning.w));
    material.occlusion = saturate(lerp(1.0, indirectAO, surfaceTuning.z));
    if (debugView == 9) return material.occlusion.xxx;
    // Actual linear RGB multiplier used by the diffuse lobe, not the scalar input.
    if (debugView == 28) return PbrDiffuseOcclusion(material.occlusion, material.diffuseColor);
    const float4 probeAndVarianceTuning = extendedSurface ? asfloat(NativePbrMaterialState.Load(16)) : 0.0;
    const float skyDiffuseWeight = probeAndVarianceTuning.z;
    const float substrateNormalLengthSquared = probeAndVarianceTuning.y > 0.0 ? 1.0 : normalLengthSquared;
    // Increase only existing normal variance during movement. Preserve zero AA,
    // smooth surfaces, and the authored roughness of static materials.
    float motionAA99=namedMaterial && all(isfinite(pixelMotion)) ?
        smoothstep(0.001,0.018,length(pixelMotion)) : 0;
    glint *= 1.0 - 0.35*motionAA99;
    const PbrView view = PbrPrepareView(
        PbrFilteredAlphaSquared(material.roughness, normalDx, normalDy, substrateNormalLengthSquared, surfaceExtension.w*(1+0.25*motionAA99)), dot(N, V));
    const float alpha = sqrt(view.alphaSquared);
    const float filteredRoughness = sqrt(alpha);
    const bool diffuseAmbient = material.occlusion > 0.0 && (any(material.diffuseColor > 0.0) || fuzz.albedo > 0.0);
    float3 bentNormal = 0.0;
#ifndef NATIVEPBR_BASIC
    const bool directionalDiffuse = diffuseAmbient && (skyDiffuseWeight > 0.0 ||
        (flags & (DiffuseProbe | UseSceneEnvironment)) == DiffuseProbe ||
        (flags & LegacyDiffuseProbe) != 0 ||
        (probeDiffuseStrength > 0.0 && (flags & DynamicProbe) != 0));
    // AO endpoints return the scalar without reading the bent direction. A
    // specular-only dynamic probe must not force a directional diffuse lookup.
    const bool directionalSpecularAO = specularAO > 0.0 && specularAO < 1.0;
    [branch] if (layerTuning.x > 0.0 && (directionalSpecularAO || directionalDiffuse || debugView == 20)) {
        const float2 xy = NativePbrBentNormalMap.Sample(NormalSampler, uv).rg * 2.0 - 1.0;
        const float3 tangentNormal = float3(xy, sqrt(saturate(1.0 - dot(xy, xy))));
        bentNormal = PbrNormalizedOrZero(mul(tangentBasis, tangentNormal));
    }
#endif
    if (debugView == 20) return any(bentNormal) ? bentNormal * 0.5 + 0.5 : 0.0;
    PbrCoat water = (PbrCoat)0;
    [branch] if (waterCoverage > 0.0) {
        water.normal = waterNormal;
        water.weight = waterCoverage;
        water.f0 = 0.0204;
        water.tint = 1.0;
        water.view = PbrPrepareView(PbrFilteredAlphaSquared(environmentTuning.x, ddx_fine(waterNormal),
            ddy_fine(waterNormal), 1.0, surfaceExtension.w), dot(waterNormal, V));
    }
    if (debugView == 12) return filteredRoughness.xxx;
    const float3 waterTransmission = water.weight > 0.0 ?
        PbrLayerTransmission(water, water.view.NoV) : 1.0;
    PbrCoat coat = (PbrCoat)0;
    float coatAlpha = 0.0;
    float3 coatTransmission = 1.0;
    [branch] if (coatWeight > 0.0) {
        coat.normal = N;
        coat.f0 = 0.04;
        coat.tint = 1.0;
        float coatLengthSquared = normalLengthSquared;
        float3 coatDx = normalDx, coatDy = normalDy;
        [branch] if ((flags & CoatExtension) != 0) {
            const float4 tuning = asfloat(NativePbrMaterialState.Load(9));
            coat.tint = tuning.rgb;
            coat.f0 = tuning.a;
            [branch] if ((flags & CoatColorTexture) != 0) {
                const float4 sampleColor = NativePbrCoatColorMap.Sample(DiffuseSampler, uv);
                coat.tint *= sampleColor.rgb;
                coatWeight *= saturate(sampleColor.a);
            }
            [branch] if ((flags & CoatNormalTexture) != 0) {
                const float4 sampleNormal = NativePbrCoatNormalMap.Sample(NormalSampler, uv);
                const float3 tangentNormal = sampleNormal.xyz * 2.0 - 1.0;
                const float3 worldNormal = PbrNormalizedOrZero(mul(tangentBasis, tangentNormal));
                if (dot(worldNormal, meshNormal) > 0.0) coat.normal = worldNormal;
                coatLengthSquared = dot(tangentNormal, tangentNormal);
                coatDx = ddx_fine(coat.normal);
                coatDy = ddy_fine(coat.normal);
                coatRoughness = max(0.045, coatRoughness * sampleNormal.a);
            }
        }
        coat.weight = coatWeight;
        coat.view = PbrPrepareView(PbrFilteredAlphaSquared(coatRoughness, coatDx, coatDy, coatLengthSquared),
            dot(coat.normal, V));
        coatAlpha = sqrt(coat.view.alphaSquared);
        coatRoughness = sqrt(coatAlpha);
        const float transmission = 1.0 - coat.f0;
        coatTransmission = lerp(1.0, transmission * transmission *
            (1.0 - PbrFresnelFactor(coat.view.NoV)) * coat.tint * coat.tint, coatWeight);
    }
    const float4 materialExtension = asfloat(NativePbrMaterialState.Load(10));
    const float strength = materialExtension.w > 0.0 ? materialExtension.w - 1.0 :
        ((flags & LiveEnvScale) != 0 ? asfloat(state.w) : EnvmapData.x) * MaterialData.x;
    PbrAnisotropy anisotropy = (PbrAnisotropy)0;
    [branch] if (PbrAdvancedFeatures && materialExtension.z != 0.0) {
        const float3 tangent = float3(tangentBasis[0].x, tangentBasis[1].x, tangentBasis[2].x);
        const float3 projected = tangent - N * dot(tangent, N);
        if (dot(projected, projected) > 1e-8) {
            anisotropy.tangent = PbrNormalizedOrZero(projected);
            anisotropy.bitangent = cross(N, anisotropy.tangent);
            anisotropy.amount = materialExtension.z;
        }
    }
    const bool liveEnvironment = (flags & LiveEnvironment) != 0;
    const bool useCube = (flags & UseSceneEnvironment) == 0;
    const bool useReflection = strength > 0.0 && sceneTuning.y > 0.0;
    // Mode 3 is reserved for a validated, already illuminated ENB cube.
    const bool enb68 = liveEnvironment && environmentTuning.z == 4.0;
    const bool enbCube = enb68 || (liveEnvironment && environmentTuning.z == 3.0);
    // x: adaptation view present, y: SSIL weight, z: reflection filtering.
    float4 enbOptions = 0.0;
    float eyeDark = 0.0;
    uint features = 0;
    float aoAmount = 0.0;
    [branch] if (enb68 || namedMaterial) {
        enbOptions = asfloat(NativePbrMaterialState.Load(27));
        features = (uint)enbOptions.w;
        aoAmount = saturate(float((features >> 6) & 255u) / 255.0);
        [branch] if (enbOptions.x > 0.0) {
            float previousGrey = NativePbrAdaptation.Load(int3(0,0,0));
            // Do not apply the preset's exposure divisor twice.
            if (previousGrey > 0.0 && previousGrey < 16.0)
                eyeDark = (features & 8u) != 0 ?
                    1.0 - smoothstep(log2(0.38), 0.0, log2(max(previousGrey, 1e-5))) :
                    1.0 - smoothstep(0.38, 1.0, previousGrey);
        }
    }
    // Reduce the existing deferred SSR request only. Never create a hit or
    // sample a later pass; keep the engine fade and let ENB own composition.
    if (enb68 && namedMaterial && enbOptions.z > 0.0 && isfinite(filteredRoughness)) {
        float smoothLayer = saturate(max(coatWeight,waterCoverage));
        ssrCoverage99 = lerp(1.0 - smoothstep(0.28,0.82,filteredRoughness),1.0,smoothLayer);
    }
    float4 timing99 = namedMaterial ? asfloat(NativePbrMaterialState.Load(28)) : 0;
    if(!enb68 && timing99.y>0 && isfinite(filteredRoughness))
        ssrCoverage99=lerp(1-smoothstep(0.28,0.82,filteredRoughness),1.0,saturate(max(coatWeight,waterCoverage)));
    float2 hits99=0;
    float3 layers99=0, travel99=0, sources99=0;
    // Use the same projection and previous skinned position as motion reprojection.
    float w99=isfinite(previousClipW99) ? previousClipW99 : 0;
    float traceTrust99=timing99.y>0 ? timing99.w*saturate(SSRParams.w) : 0;
    const EnbField80 field80 = ReadEnb80(features,lampScreenPosition,timing99.x>0 ? float2(0,0) : pixelMotion,aoAmount,saturate(enbOptions.y));
    if(timing99.z==6) return float3(material.occlusion,specularAO,field80.aoLoss);
    if(timing99.z==7) return float3(field80.skyContrast*.5+.5,field80.rejectedHDR);
    if(timing99.z==8) return float3(timing99.x,1.0-float((features>>17)&127u)/127.0,timing99.y*timing99.w);
    float3 removedFill99=0;
    if (debugView == 32) return float3(field80.aoLoss,field80.ilCoverage,field80.skyLoss);
    if (debugView == 33) return 0.5 * field80.iblTint;
    if (debugView == 29) return float3(aoAmount,enbOptions.y,eyeDark);
    if (debugView == 30) return float3((features & 1u)!=0,(features & 4u)!=0,enbOptions.z>=2.0);
    const bool legacyCube = environmentTuning.z == 2.0 ||
        (environmentTuning.z == 0.0 && (flags & (DecodeEnvironment | LegacyEnvironment)) != 0);
    const bool collectPointBounce = useReflection && useCube &&
        legacyCube && sceneTuning.w > 0.0;
    float3 probeDirection = reflection;
    float3 environmentNormal = N;
    [branch] if (useReflection && anisotropy.amount != 0.0) {
        const float3 axis = anisotropy.amount > 0.0 ? anisotropy.bitangent : anisotropy.tangent;
        const float3 bent = V - axis * dot(V, axis);
        if (dot(bent, bent) > 1e-6) {
            const float blend = abs(anisotropy.amount) * (1.0 - filteredRoughness);
            environmentNormal = normalize(lerp(N, normalize(bent), blend));
            probeDirection = reflect(-V, environmentNormal);
        }
    }
    const float skyOcclusion = probeAndVarianceTuning.x;
    if (debugView == 10) return PbrMaterialSpecularOcclusion(view.NoV, specularAO, filteredRoughness,
        namedMaterial, scalarAO, bentNormal, probeDirection).xxx;
    if (debugView == 21) return PbrSkyVisibility(probeDirection, filteredRoughness, skyOcclusion).xxx;
    float3 environmentDirection = probeDirection;
    float reflectionFootprintLod = 0.0;
    float probeFootprintLod = 0.0;
    const float3 meshReflection = reflect(-V, meshNormal);
    [branch] if (extendedSurface && useReflection && (flags & DynamicProbe) != 0)
        probeFootprintLod = NativePbrSceneProbe.CalculateLevelOfDetailUnclamped(EnvSampler, meshReflection);
    [branch] if (useReflection && useCube) {
        environmentDirection = PbrDominantReflection(environmentNormal, probeDirection, alpha);
        // The normal-map variance is already included in the GGX roughness.
        // Use only the mesh and view footprint for cubemap minification.
        [branch] if (liveEnvironment) {
            reflectionFootprintLod =
                NativePbrLiveEnvironment.CalculateLevelOfDetailUnclamped(EnvSampler, meshReflection);
        } else {
            reflectionFootprintLod = TexEnvSampler.CalculateLevelOfDetailUnclamped(EnvSampler, meshReflection);
        }
    }
    const float normalAlignment = saturate(dot(meshNormal, N));
    material.roughness = filteredRoughness;
    const bool integrated = PbrHasIntegratedDfg(flags);
    const bool compensateDirect = integrated || namedMaterial;
    const float2 dfg = PbrMaterialDfg(view.NoV, material.roughness, integrated);
    const uint4 outputControls = namedMaterial ? NativePbrMaterialState.Load(25) : 0;
    float3 directEnergy = compensateDirect ? PbrSpecularEnergyCompensation(material.f0, dfg) : 1.0;
    [branch] if (integrated && outputControls.z != 0 && metallic > 0.0)
        directEnergy = lerp(directEnergy, PbrColoredMetalDirectCompensation(material.baseColor, dfg), metallic);
    PbrLighting lighting = (PbrLighting)0;
    float3 localPointField = 0.0;

    [branch] if (sunVisibility != 0.0 && any(DirLightColor.xyz != 0.0)) {
        PbrAccumulateDirect(lighting, material, view, N, meshNormal, normalAlignment, V,
            PbrNormalizedOrZero(DirLightDirection.xyz), DirLightColor.xyz * sunVisibility,
            microShadowStrength, microShadowAperture, fuzz, glint, coat, glintFocus,
            PbrAdvancedFeatures ? lightingDetail.z : 0.0, anisotropy, directEnergy, 0.0, 1.0, water);
    }
    const bool lampBridge=(state.y & 256u)!=0;
    float3 extraIncident = 0.0;
    int extraLights=0;
    [branch] if (lampBridge && lightCount==7) extraLights=(int)clamp(LampData[0].x,0.0,64.0);
    [loop] for (int light = 0; light < lightCount+extraLights; ++light) {
        float4 pointPosition;
        float3 pointColor;
        [branch] if (expanded93) {
            pointPosition=ExpandedPosition[min(light,24)];
            pointColor=ExpandedColor[min(light,24)].rgb;
            if (!all(isfinite(pointPosition)) || !all(isfinite(pointColor)) || !any(pointColor)) continue;
        } else if (light < lightCount) {
            pointPosition=PointLightPosition[min(light,6)];
            pointColor=PointLightColor[min(light,6)].rgb;
        } else {
            uint extra=min((uint)(light-lightCount),63u);
            pointPosition=LampData[1+extra];
            pointColor=LampData[65+extra].rgb;
        }
        if (light >= lightCount && (!all(isfinite(pointPosition)) || !all(isfinite(pointColor)))) continue;
        if (pointPosition.w <= 0.0) {
            continue;
        }
        const float3 direction = pointPosition.xyz - position;
        const float distanceSquared = dot(direction, direction);
        const float radiusSquared = max(1e-12, pointPosition.w * pointPosition.w);
        if (distanceSquared <= 1e-12 || distanceSquared >= radiusSquared) {
            continue;
        }
        float visibility = 1.0;
#if defined(SHADOW_DIR) || defined(DEFSHADOW)
        if (light < min(4, shadowCount)) {
            const int index = clamp((int)ShadowLightMaskSelect[light], 0, 3);
            visibility = shadowMask[index];
        }
#endif
        [branch] if (lampBridge) visibility *= LampVisibility(light,-direction,lampScreenPosition,(state.y & 512u)!=0);
        const float attenuation = saturate(1.0 - distanceSquared / radiusSquared);
        [branch] if (collectPointBounce) {
            // Nearby point lights also illuminate surrounding surfaces. Use a
            // small residual under direct shadow to approximate that bounce.
            localPointField += max(0.0, pointColor) * (attenuation * lerp(0.15, 1.0, visibility));
        }
        if (visibility == 0.0) {
            continue;
        }
        const float3 L = direction * rsqrt(max(1e-12, distanceSquared));
        // A finite lamp footprint keeps a point light from producing a
        // needle-like GGX peak on almost mirror-smooth metals.
        const float legacyLampRoughness = lerp(0.10, 0.24, attenuation) * saturate(orm.b);
        float lampRoughness = surfaceExtension.x > 0.0 ? 0.0 : legacyLampRoughness;
        float3 specularDirection = L;
        float normalization = 1.0;
        [branch] if (surfaceExtension.x > 0.0) {
            // Move the specular sample toward the closest point on the emitter to the reflected ray.
            const float3 offset = max(dot(direction, reflection), 0.0) * reflection - direction;
            const float radius = min(surfaceExtension.x, 0.95 * sqrt(distanceSquared));
            const float3 sampleDirection = direction + offset * saturate(radius * rsqrt(max(dot(offset, offset), 1e-8)));
            specularDirection = normalize(sampleDirection);
            const float spread = 0.5 * radius * rsqrt(distanceSquared);
            if (outputControls.w != 0)
                lampRoughness = legacyLampRoughness * (1.0 - smoothstep(0.0, max(1e-4, legacyLampRoughness * legacyLampRoughness), spread));
            const float referenceAlpha = max(alpha, lampRoughness * lampRoughness);
            const float energy = referenceAlpha / (referenceAlpha + spread);
            normalization = energy * energy;
        }
        // Broaden only provider lights, using a small virtual emitter
        // when no explicit source radius was authored.
        if (light >= lightCount) {
            pointColor = max(0.0, pointColor);
            if ((features & 16u) != 0 && surfaceExtension.x <= 0.0) {
                float angularRadius = min(0.12, 0.008 * pointPosition.w * rsqrt(distanceSquared));
                float original = max(alpha, lampRoughness * lampRoughness);
                float widened = min(1.0, original + angularRadius);
                lampRoughness = sqrt(widened);
            }
            if (debugView == 31) extraIncident += pointColor * attenuation * visibility;
        }
        if (debugView == 31 && expanded93 && light >= 7) extraIncident += pointColor * attenuation * visibility;
        const float lampAlpha = lampRoughness * lampRoughness;
        const PbrView lampView = PbrPrepareView(max(view.alphaSquared, lampAlpha * lampAlpha), view.NoV);
        PbrAccumulateDirect(lighting, material, lampView, N, meshNormal, normalAlignment, V, L,
            pointColor * (attenuation * visibility), microShadowStrength, microShadowAperture,
            fuzz, glint, coat, glintFocus, PbrAdvancedFeatures ? lightingDetail.z : 0.0, anisotropy,
            directEnergy, specularDirection, normalization, water);
    }
    if (debugView == 31) return extraIncident / (1.0 + extraIncident);
    const float3 legacyEmission = material.baseColor * EmitColor.rgb;
    float3 emission = 0.0;
    float3 diffuse = PbrDirectDiffuse(lighting, material);
    [branch] if (PbrAdvancedFeatures && (flags & EmissiveTexture) != 0) {
        emission = max(0.0, NativePbrEmissiveMap.Sample(DiffuseSampler, uv).rgb) *
            materialExtension.y;
    } else {
        diffuse += legacyEmission;
    }
    [branch] if (!compensateDirect) {
        // Preserve the broad-lobe approximation on the unmarked legacy route.
        const float3 multiScatter = (0.55 * material.roughness) * material.f0 * material.f0;
        lighting.specular += lighting.diffuseIrradiance * multiScatter;
    }
    lighting.specular *= surfaceTuning.y;
    if (debugView == 5) return PbrSceneColor(max(0.0, lighting.specular));
    float3 indirectSpecular = 0.0;
    float3 indirectDiffuse = 0.0;
    float3 staticSpecular = 0.0;
    float3 mipDebug = 0.0;
    float3 skyDebug = 0.0;
    const float horizon = saturate(1.0 + dot(reflection, meshNormal));
    const bool specularAmbient = useReflection && specularAO > 0.0 && (horizon > 0.0 || water.weight > 0.0);
    [branch] if (diffuseAmbient || specularAmbient) {
        const float localReflection = specularAmbient ? saturate(probeAndVarianceTuning.w) : 0.0;
        float indoorSky = 0.0;
        float volumeWeight = 0.0;
        float weightSum = 0.0;
        const float3 worldPosition = position + CurrentPosAdjust.xyz;
        const uint roomData = localReflection > 0.0 ? (uint)asfloat(NativePbrMaterialState.Load(25).y) : 0u;
        const uint roomMask = roomData & 15u;
        float4 roomWeights = 0.0;
        float roomWeightSum = 0.0;
        float3 toMin = 0.0;
        float3 toMax = 0.0;
        [branch] if ((diffuseAmbient && skyDiffuseWeight > 0.0) || localReflection > 0.0) {
            [loop] for (int volume = 0; volume < 4; ++volume) {
                const float4 volumeMin = asfloat(NativePbrMaterialState.Load(17 + 2 * volume));
                if (volumeMin.w <= 0.0) break;
                indoorSky = 1.0;
                const float4 volumeMaxAndFade = asfloat(NativePbrMaterialState.Load(18 + 2 * volume));
                const float3 fromMin = worldPosition - volumeMin.xyz;
                const float3 fromMax = volumeMaxAndFade.xyz - worldPosition;
                const float3 toEdge = min(fromMin, fromMax);
                const float weight = smoothstep(0.0, volumeMaxAndFade.w, min(toEdge.x, min(toEdge.y, toEdge.z)));
                toMin += fromMin * weight;
                toMax += fromMax * weight;
                weightSum += weight;
                // Box-edge weights are position-only. Share them across base,
                // clearcoat and water; parallax direction and mip stay per lobe.
                if ((roomMask & (1u << volume)) != 0) {
                    roomWeights += weight * float4(volume == 0, volume == 1, volume == 2, volume == 3);
                    roomWeightSum += weight;
                }
            }
            // Overlapping volumes share the material's cube. Fade between their proxy bounds.
            volumeWeight = saturate(weightSum);
            toMin /= max(weightSum, 1e-6);
            toMax /= max(weightSum, 1e-6);
        }
        const float projectionWeight = enbCube || legacyCube || !useCube ? 0 : volumeWeight * localReflection;
        const float probeLastMip = (flags & DynamicProbe) != 0 ? PbrSceneProbeLastMip() : 0.0;
        float3 weight = PbrEnvironmentWeight(material.f0, dfg);
        float3 diffuseWeight = weight;
        // Fractional metalness represents a coverage mix. Dielectric diffuse
        // transmission must use its own Fresnel term, even on filtered texels.
        [branch] if (namedMaterial && metallic > 0.0 && metallic < 1.0) {
            diffuseWeight = PbrEnvironmentWeight(material.diffuseF0, dfg);
            weight = lerp(diffuseWeight, PbrEnvironmentWeight(material.baseColor, dfg), metallic);
        }
        const float3 constantAmbient = float3(DirectionalAmbient[0].w, DirectionalAmbient[1].w,
            DirectionalAmbient[2].w) + IBLParams.yzw * IBLParams.x;
        const float3 ambient = mul((float3x3)DirectionalAmbient, N) + constantAmbient;
        // Captured radiance already includes scene illumination. Only temper the
        // darkest rooms, using indirect and local light rather than N dot L.
        const float3 luma67 = float3(0.2126, 0.7152, 0.0722);
        const float localLux = dot(max(0.0, constantAmbient) + 0.12 * max(0.0, lighting.diffuseIrradiance), luma67);
        const float cubeGain = enbCube ? 0.62 + 0.38 * localLux / (0.055 + localLux) : 1.0;
        uint width = 0, height = 0, mipCount = 0;
        const float diffuseProbeWeight = indirectTuning.x > 0.0 ? indirectTuning.x - 1.0 : strength;
        const bool useDiffuseProbe = useCube && diffuseProbeWeight > 0.0 && (flags & DiffuseProbe) != 0;
        const bool useLegacyDiffuseProbe = diffuseProbeWeight > 0.0 && (flags & LegacyDiffuseProbe) != 0;
        [branch] if (diffuseAmbient) {
            float3 irradiance = ambient;
            const bool hasBentNormal = any(bentNormal);
            const float3 diffuseNormal = hasBentNormal ? bentNormal : N;
            // Retain directional ambient. Blend a bounded amount of low-frequency
            // color instead of adding an extra irradiance term on top of SSIL.
            [branch] if (enbCube && diffuseProbeWeight > 0.0 && metallic < 1.0) {
                float3 bounce;
                // At roughness one the GGX kernel integrates cosine-weighted radiance.
                [branch] if (enbOptions.z >= 2.0 && (features & 5u) != 0)
                    bounce = max(0.0, NativePbrGgx.SampleLevel(EnvSampler, diffuseNormal, 4.0).rgb);
                else bounce = max(0.0, NativePbrLiveEnvironment.SampleLevel(EnvSampler, diffuseNormal, 8.0).rgb);
                // Cosine irradiance fraction of the upper hemisphere for
                // the diffuse (bent when available) normal in world space.
                float upper = saturate(0.5 + 0.5 * diffuseNormal.z);
                float skyOccluded = field80.skyLoss * ((features & 3u)==3u ? upper : 1.0);
                bounce *= lerp(1.0,field80.iblTint,0.22 * (1.0 - skyOccluded));
                const float level = dot(bounce, luma67);
                // Limit extra light, never multiply material AO into the scene twice.
                float overlap = aoAmount * (1.0 - material.occlusion);
                float skyBudget = (features & 3u) == 3u ?
                    ((features & 32768u) != 0 ? 0.10*skyOccluded : 0.10) : 0.0;
                // Only charge the sky cap for loss not already covered by material AO.
                skyBudget *= 1.0 - saturate(overlap);
                const float cap = (1.45 - 0.45 * overlap - skyBudget) * dot(max(0.0, ambient), luma67);
                bounce *= min(1.0, cap / max(level, 1e-4));
                // Reduce only the additional lift where ENB supplies occlusion
                // or indirect light. Never shadow Lamplighter direct terms twice.
                // AO and sky visibility overlap. Combine losses on remaining energy
                // so a dark corner cannot consume the same bounce twice.
                float3 budget = (1.0-0.55*field80.aoLoss) * (1.0-0.35*field80.ilOverlap) *
                                (1.0-0.35*skyOccluded);
                removedFill99=max(0.0,bounce-ambient)*(1.0-saturate(budget));
                bounce-=removedFill99;
                irradiance = lerp(ambient, bounce, lerp(0.16, 0.06, saturate(enbOptions.y)) * saturate(diffuseProbeWeight) * saturate(32.0 * level));
            } else [branch] if (useDiffuseProbe) {
                // At GGX roughness 1 the reflected directions have a uniform
                // PDF. The baker's cosine weighting produces irradiance / pi.
                // SampleLevel clamps to the last exposed mip of the cube.
                const float3 probeIrradiance = SamplePbrEnvironment(diffuseNormal, 15.0, liveEnvironment);
                irradiance = lerp(max(0.0, ambient), max(0.0, probeIrradiance), saturate(diffuseProbeWeight));
            } else {
                [branch] if (useLegacyDiffuseProbe) {
                    const float4 probe = NativePbrLegacyDiffuseIrradiance.SampleLevel(EnvSampler, diffuseNormal, 0);
                    const float sceneLuminance = dot(max(0.0, ambient), float3(0.2126, 0.7152, 0.0722));
                    const float blend = 0.5 * saturate(diffuseProbeWeight) * saturate(12.5 * probe.a);
                    irradiance = lerp(ambient, probe.rgb * sceneLuminance, blend);
                }
            }
            [branch] if (probeDiffuseStrength > 0.0 && (flags & DynamicProbe) != 0) {
                // The widest probe mip approximates low-frequency incident light.
                // Preserve the mesh-normal fallback and the static field at low confidence.
                const float3 captureNormal = hasBentNormal ? bentNormal : meshNormal;
                const float4 captured = NativePbrSceneProbe.SampleLevel(EnvSampler, captureNormal, probeLastMip);
                const float3 luma = float3(0.2126, 0.7152, 0.0722);
                const float3 estimate = probeGain * max(0.0, captured.rgb) / max(captured.a, 1e-4);
                const float limit = 0.08 + 2.0 * dot(max(0.0, irradiance), luma) +
                    0.25 * dot(max(0.0, lighting.diffuseIrradiance), luma);
                const float scale = min(1.0, limit / max(dot(estimate, luma), 1e-4));
                const float confidence = smoothstep(0.05, 0.65, captured.a);
                irradiance = lerp(irradiance, estimate * scale, 0.65 * probeDiffuseStrength * confidence * probeOpacity);
            }
            [branch] if (skyDiffuseWeight > 0.0) {
                const float skyVisibility = indoorSky > 0.0 ? volumeWeight : PbrSkyVisibility(diffuseNormal, 1.0, skyOcclusion);
                [branch] if (skyVisibility > 0.0) {
                    // The last GGX mip of a NativePBR sky map contains cosine-weighted irradiance.
                    const float3 skyIrradiance = NativePbrSkyEnvironment.SampleLevel(EnvSampler, diffuseNormal, 15.0).rgb;
                    irradiance = lerp(irradiance, max(0.0, skyIrradiance), skyDiffuseWeight * skyVisibility);
                }
            }
#if defined(CHARACTER_LIGHT)
            // Skyrim's optional camera fill belongs to the diffuse lobe.
            const float secondary = saturate(dot(float2(0.164399, -0.986394), N.yz));
            const float fill = view.NoV * CharacterLightParams.x + secondary * CharacterLightParams.y;
            const float noise = TexProjectedNoiseSampler.Sample(ProjectedNoiseSampler, float2(1, 1)).x;
            irradiance += fill * clamp(CharacterLightParams.z * noise, 0.0, CharacterLightParams.w);
#endif
            // Metallic threads should retain their conductor lobe instead of
            // receiving the entire dielectric fibre tint in indirect light.
            float fibre = fuzz.albedo * ((features & 32u) != 0 ? 1.0 - metallic : 1.0);
            indirectDiffuse = max(0.0, irradiance) * (material.diffuseColor * (1.0 - diffuseWeight) *
                (1.0 - fibre) * coatTransmission + fuzz.tint * fibre) *
                PbrDiffuseOcclusion(material.occlusion, material.diffuseColor) * indirectVisibility * waterTransmission;
        }
        [branch] if (specularAmbient) {
            const float roomScale = roomWeightSum > 0.0 ? localReflection / max(1.0, weightSum) : 0.0;
            const float roomFallbackWeight = 1.0 - saturate(roomWeightSum * roomScale);
            [branch] if (liveEnvironment) {
                NativePbrLiveEnvironment.GetDimensions(0, width, height, mipCount);
            } else if (useCube) {
                TexEnvSampler.GetDimensions(0, width, height, mipCount);
            }
            float3 radiance = 0.0;
            float3 coatRadiance = 0.0;
            float3 legacyPattern = 1.0;
            float legacyPatternWeight = 0.0;
            float3 coatRay = reflection;
            [branch] if (coatWeight > 0.0) coatRay = PbrDominantReflection(coat.normal, reflect(-V, coat.normal), coatAlpha);
            const float3 localBounce = 0.18 * max(0.0, lighting.diffuseIrradiance);
            bool fallback = mipCount == 0;
            [branch] if (!fallback) {
                const float lastMip = float(mipCount - 1);
                const float legacyBias = legacyCube ? surfaceExtension.z : 0.0;
                const float lod = PbrReflectionMip(PbrStaticRoughness(material.roughness, environmentTuning.w), lastMip, reflectionFootprintLod, legacyBias);
                const float3 staticRay = PbrLocalReflectionDirection(environmentDirection, toMin, toMax, projectionWeight * (1.0 - alpha));
                radiance = SamplePbrEnvironment(staticRay, lod, liveEnvironment);
                [branch] if (enbOptions.z > 0.0)
                    radiance = PbrEnbFiltered(normalize(staticRay), material.roughness, lod, radiance, enbOptions.z);
                radiance *= cubeGain;
                fallback = !all(isfinite(radiance)) || (width == 1 && height == 1 && all(radiance == 0.0));
                if (debugView == 15 && !fallback) {
                    const float relativeMip = lod / max(lastMip, 1.0);
                    mipDebug.rg = legacyCube ? float2(0.0, relativeMip) : float2(relativeMip, 0.0);
                }
                [branch] if (coatWeight > 0.0 && !fallback) {
                    const float coatLod = PbrReflectionMip(PbrStaticRoughness(coatRoughness, environmentTuning.w), lastMip, reflectionFootprintLod, legacyBias);
                    const float3 staticCoatRay = PbrLocalReflectionDirection(coatRay, toMin, toMax, projectionWeight * (1.0 - coatAlpha));
                    coatRadiance = SamplePbrEnvironment(staticCoatRay, coatLod, liveEnvironment);
                    [branch] if (enbOptions.z > 0.0)
                        coatRadiance = PbrEnbFiltered(normalize(staticCoatRay), coatRoughness, coatLod, coatRadiance, enbOptions.z);
                    coatRadiance *= cubeGain;
                }
                [branch] if ((flags & DecodeEnvironment) != 0) {
                    radiance = PbrDecodeSrgb(radiance);
                    [branch] if (coatWeight > 0.0) coatRadiance = PbrDecodeSrgb(coatRadiance);
                }
                [branch] if (legacyCube && !fallback) {
                    float3 coarse = SamplePbrEnvironment(environmentDirection, lastMip, liveEnvironment);
                    [branch] if ((flags & DecodeEnvironment) != 0) coarse = PbrDecodeSrgb(coarse);
                    const float3 roomBounce = min(0.18 * localPointField * sceneTuning.w, max(0.0, constantAmbient) + 0.04);
                    const float3 scene = PbrDirectionalAmbient(environmentDirection, constantAmbient) + roomBounce;
                    const float3 pattern = PbrLegacyReflectionPattern(radiance, coarse, material.roughness);
                    legacyPattern = pattern;
                    legacyPatternWeight = saturate(dot(max(0.0, coarse), float3(0.2126, 0.7152, 0.0722)) / 0.04);
                    radiance = scene * pattern;
                    [branch] if (coatWeight > 0.0) {
                        float3 coatCoarse = SamplePbrEnvironment(coatRay, lastMip, liveEnvironment);
                        [branch] if ((flags & DecodeEnvironment) != 0) coatCoarse = PbrDecodeSrgb(coatCoarse);
                        const float3 coatScene = PbrDirectionalAmbient(coatRay, constantAmbient) + roomBounce;
                        coatRadiance = PbrCalibrateLegacyReflection(coatRadiance, coatCoarse, coatScene, coatRoughness);
                    }
                }
            }
            [branch] if (fallback) {
                const float3 ray = useCube ? environmentDirection : PbrDominantReflection(environmentNormal, probeDirection, alpha);
                radiance = PbrDirectionalAmbient(ray, constantAmbient) + localBounce * alpha;
                [branch] if (coatWeight > 0.0) {
                    coatRadiance = PbrDirectionalAmbient(coatRay, constantAmbient) + localBounce * coatAlpha;
                }
            }
            [branch] if (roomWeightSum > 0.0) {
                radiance = PbrBlendRoomReflection(radiance, environmentDirection, worldPosition,
                    PbrStaticRoughness(material.roughness, environmentTuning.w), alpha,
                    reflectionFootprintLod, localReflection, roomWeights, roomScale, roomFallbackWeight, roomData);
                if (coatWeight > 0.0) coatRadiance = PbrBlendRoomReflection(coatRadiance, coatRay, worldPosition,
                    PbrStaticRoughness(coatRoughness, environmentTuning.w), coatAlpha,
                    reflectionFootprintLod, localReflection, roomWeights, roomScale, roomFallbackWeight, roomData);
            }
            // Fill belongs to the fallback. It should recede when the probe
            // has observed the reflection direction.
            const float3 fill = max(0.0, ambient + localBounce) * (0.5 * sceneTuning.z);
            float skyLastMip = 0.0;
            [branch] if (layerTuning.y > 0.0) {
                uint skyWidth = 0, skyHeight = 0, skyLevels = 0;
                NativePbrSkyEnvironment.GetDimensions(0, skyWidth, skyHeight, skyLevels);
                skyLastMip = float(max(1u, skyLevels) - 1u);
            }
            const float baseSkyWeight = PbrSkyReflectionWeight(probeDirection, material.roughness, layerTuning.y, skyOcclusion);
            const float3 skyRadiance = PbrSkyReflection(probeDirection, material.roughness, reflectionFootprintLod,
                baseSkyWeight, skyLastMip);
            const float3 staticRadiance = radiance + skyRadiance + fill / max(1.0, strength);
            const bool useProbe = (flags & DynamicProbe) != 0 && probeSpecularWeight > 0.0;
            // Preserve local radiance inside the box. A moving observer probe never
            // supplies more than its uncovered fraction plus a small near-field term.
            const float roomShare99=1-roomFallbackWeight;
            const float probeWeight = saturate(probeSpecularWeight * probeOpacity) * (1-0.8*roomShare99);
            const float sceneLuminance = dot(max(0.0, ambient + localBounce), float3(0.2126, 0.7152, 0.0722));
            float3 reflectedLight = staticRadiance;
            float confidence = 0.0;
            [branch] if (useProbe) {
                float probeMip;
                reflectedLight = PbrBlendSceneReflection(staticRadiance, probeDirection, material.roughness,
                    sceneLuminance, probeWeight, probeGain, probeFootprintLod, probeLastMip, confidence, probeMip);
                if (debugView == 15 && confidence > 0.0) mipDebug.b = probeMip;
            }
            const float3 baseWeight = strength * weight * coatTransmission *
                PbrMaterialSpecularOcclusion(view.NoV, specularAO, material.roughness, namedMaterial, scalarAO, bentNormal, probeDirection);
            float3 lowLightMetalReflection = 0.0;
            [branch] if (namedMaterial && extendedSurface && metallic > 0.0) {
                const float darkMetal = asfloat(NativePbrMaterialState.Load(26).w);
                const float3 luminanceWeights = float3(0.2126, 0.7152, 0.0722);
                const float lightLevel = max(sceneLuminance, max(dot(max(0.0, reflectedLight), luminanceWeights),
                    dot(max(0.0, lighting.diffuseIrradiance), luminanceWeights)));
                // Keep the synthetic metal fill out of occluded crevices.
                const float cavity = (features & 32u) != 0 ? sqrt(saturate(specularAO)) : 1.0;
                const float fill = metallic * cavity * (1.0 - 0.5 * field80.aoLoss - 0.3 * field80.skyLoss * saturate(0.5 + 0.5 * probeDirection.z)) * PbrLowLightMetalFill(lightLevel, darkMetal) * (enbCube ? 0.35 - 0.15 * eyeDark : 1.0);
                [branch] if (fill > 0.0) {
                    // A broad virtual environment retains shape without requiring another texture.
                    const float band = saturate(0.5 + dot(probeDirection, float3(0.32, -0.20, 0.59)));
                    const float pattern = lerp(0.45 + 0.8 * band, 0.83, material.roughness);
                    lowLightMetalReflection = fill * pattern * lerp(1.0, legacyPattern, 0.6 * legacyPatternWeight);
                }
            }
            // Only tint the rough conductor lobe, with no gain on neutral IBL.
            reflectedLight *= lerp(1.0,field80.iblTint,0.16 * metallic * material.roughness * (1.0-field80.skyLoss));
            [branch] if (timing99.y>0 && namedMaterial && (!fallback || confidence>0)) {
                float trust99 = timing99.w;
                reflectedLight=Hybrid99(reflectedLight,lampScreenPosition,pixelDepth99,pixelMotion,
                    material.roughness,trust99,hits99);
                reflectedLight=Trace99(reflectedLight,lampScreenPosition,pixelDepth99,pixelMotion,
                    material.roughness,traceTrust99,mul(PreviousViewProjMatrixUnjittered,float4(probeDirection,0)),
                    w99,layers99.x,travel99.x);
                hits99*=1-layers99.x;
                hits99.x+=layers99.x;
                lowLightMetalReflection *= 1-saturate(hits99.x+hits99.y);
            }
            float remaining99=1-saturate(hits99.x+hits99.y);
            sources99=remaining99*float3(enbCube?(1-confidence)*roomFallbackWeight:0,
                confidence,(1-confidence)*roomShare99);
            float3 environmentSpecular = (reflectedLight + lowLightMetalReflection) * baseWeight;
            const bool showComponents = debugView == 13 || debugView == 14;
            if (debugView == 19) skyDebug = skyRadiance * (1.0 - confidence) * baseWeight;
            if (showComponents) staticSpecular = (staticRadiance * (1.0 - confidence) + lowLightMetalReflection) * baseWeight;
            [branch] if (coatWeight > 0.0) {
                const float3 coatMirror = reflect(-V, coat.normal);
                const float coatSkyWeight = PbrSkyReflectionWeight(coatMirror, coatRoughness, layerTuning.y, skyOcclusion);
                const float3 coatSky = PbrSkyReflection(coatMirror, coatRoughness, reflectionFootprintLod,
                    coatSkyWeight, skyLastMip);
                const float3 coatFallback = coatRadiance + coatSky + fill / max(1.0, strength);
                float3 coatLight = coatFallback;
                float coatConfidence = 0.0;
                [branch] if (useProbe) {
                    float coatMip;
                    coatLight = PbrBlendSceneReflection(coatFallback, coatMirror, coatRoughness,
                        sceneLuminance, probeWeight, probeGain, probeFootprintLod, probeLastMip, coatConfidence, coatMip);
                }
                if(traceTrust99>0){
                    coatLight=Trace99(coatLight,lampScreenPosition,pixelDepth99,pixelMotion,coatRoughness,
                        traceTrust99,mul(PreviousViewProjMatrixUnjittered,float4(coatMirror,0)),w99,layers99.y,travel99.y);
                }
                const float3 coatReflectance = PbrEnvironmentWeight(coat.f0.xxx,
                    PbrMaterialDfg(coat.view.NoV, coatRoughness, integrated));
                const float3 coatSpecularWeight = strength * coatReflectance *
                    (coatWeight * PbrMaterialSpecularOcclusion(coat.view.NoV, specularAO, coatRoughness,
                        namedMaterial, scalarAO, bentNormal, coatMirror));
                environmentSpecular += coatLight * coatSpecularWeight;
                if (showComponents) staticSpecular += coatFallback * (1.0 - coatConfidence) * coatSpecularWeight;
                if (debugView == 19) skyDebug += coatSky * (1.0 - coatConfidence) * coatSpecularWeight;
            }
            const float visibility = (sceneTuning.y * horizon * horizon) * (1.0 - fuzz.albedo * ((features & 32u) != 0 ? 1.0 - metallic : 1.0)) * indirectVisibility;
            indirectSpecular = environmentSpecular * visibility;
            if (showComponents) staticSpecular *= visibility;
            indirectSpecular *= waterTransmission;
            if (showComponents) staticSpecular *= waterTransmission;
            if (debugView == 19) skyDebug *= waterTransmission * visibility;
            [branch] if (water.weight > 0.0 && water.view.NoV > 0.0) {
                const float roughness = sqrt(sqrt(water.view.alphaSquared));
                const float3 ray = reflect(-V, water.normal);
                const float waterSkyWeight = PbrSkyReflectionWeight(ray, roughness, layerTuning.y, skyOcclusion);
                const float3 sky = PbrSkyReflection(ray, roughness, reflectionFootprintLod, waterSkyWeight, skyLastMip);
                const float3 scene = PbrDirectionalAmbient(ray, constantAmbient);
                float3 source = scene + localBounce * (roughness * roughness);
                [branch] if (!fallback) {
                    const float lastMip = float(mipCount - 1u);
                    const float lod = PbrReflectionMip(PbrStaticRoughness(roughness, environmentTuning.w),
                        lastMip, reflectionFootprintLod, legacyCube ? surfaceExtension.z : 0.0);
                    const float3 staticWaterRay = PbrLocalReflectionDirection(ray, toMin, toMax,
                        projectionWeight * (1.0 - roughness * roughness));
                    source = SamplePbrEnvironment(staticWaterRay, lod, liveEnvironment);
                    [branch] if (enbOptions.z > 0.0)
                        source = PbrEnbFiltered(normalize(staticWaterRay), roughness, lod, source, enbOptions.z);
                    source *= cubeGain;
                    if ((flags & DecodeEnvironment) != 0) source = PbrDecodeSrgb(source);
                    [branch] if (legacyCube) {
                        float3 coarse = SamplePbrEnvironment(ray, lastMip, liveEnvironment);
                        if ((flags & DecodeEnvironment) != 0) coarse = PbrDecodeSrgb(coarse);
                        source = PbrCalibrateLegacyReflection(source, coarse, scene, roughness);
                    }
                }
                [branch] if (roomWeightSum > 0.0) source = PbrBlendRoomReflection(source, ray, worldPosition,
                    PbrStaticRoughness(roughness, environmentTuning.w), roughness * roughness,
                    reflectionFootprintLod, localReflection, roomWeights, roomScale, roomFallbackWeight, roomData);
                source += sky + fill / max(1.0, strength);
                float confidence = 0.0;
                float3 light = source;
                [branch] if (useProbe) {
                    float mip;
                    light = PbrBlendSceneReflection(source, ray, roughness, sceneLuminance,
                        probeWeight, probeGain, probeFootprintLod, probeLastMip, confidence, mip);
                }
                if(traceTrust99>0){
                    light=Trace99(light,lampScreenPosition,pixelDepth99,pixelMotion,roughness,
                        traceTrust99,mul(PreviousViewProjMatrixUnjittered,float4(ray,0)),w99,layers99.z,travel99.z);
                }
                const float waterHorizon = saturate(1.0 + dot(ray, meshNormal));
                const float3 factor = PbrEnvironmentWeight(water.f0.xxx, PbrMaterialDfg(water.view.NoV, roughness, integrated)) *
                    (water.weight * strength * sceneTuning.y * indirectVisibility * waterHorizon * waterHorizon) *
                    PbrMaterialSpecularOcclusion(water.view.NoV, specularAO, roughness, namedMaterial, scalarAO, bentNormal, ray);
                indirectSpecular += light * factor;
                if (showComponents) staticSpecular += source * (1.0 - confidence) * factor;
                if (debugView == 19) skyDebug += sky * (1.0 - confidence) * factor;
            }
        }
    }
    // Optional pre-exposure grading of the two indirect lobes only.
    [branch] if (namedMaterial && extendedSurface) {
        const float2 indirectEV = clamp(asfloat(NativePbrMaterialState.Load(26).xy), -4.0, 4.0);
        [branch] if (indirectEV.x != 0.0) indirectDiffuse *= exp2(indirectEV.x);
        [branch] if (indirectEV.y != 0.0) {
            const float specularGain = exp2(indirectEV.y);
            indirectSpecular *= specularGain;
            if (debugView == 13 || debugView == 14) staticSpecular *= specularGain;
            if (debugView == 19) skyDebug *= specularGain;
        }
    }
    if (debugView == 6) return PbrSceneColor(max(0.0, indirectSpecular));
    if (debugView == 11) return PbrSceneColor(indirectDiffuse);
    if (debugView == 13) return PbrSceneColor(max(0.0, staticSpecular));
    if (debugView == 14) return PbrSceneColor(max(0.0, indirectSpecular - staticSpecular));
    if (debugView == 15) return mipDebug;
    if (debugView == 19) return PbrSceneColor(max(0.0, skyDebug));
    // Only lift dim reflected light. Never create energy in black texels,
    // brighten emission or change the direct sun and point-light lobes.
    const float daylight = float((state.y >> 16) & 255u) / 255.0;
    [branch] if (daylight > 0.0) {
        float3 reflected = max(0.0, indirectDiffuse + indirectSpecular);
        float y = dot(reflected, float3(0.2126, 0.7152, 0.0722));
        float gain = 1.0 + 0.31 * daylight * (1.0 - smoothstep(0.015, 0.20, y));
        indirectDiffuse *= gain;
        indirectSpecular *= gain;
    }
    diffuse += indirectDiffuse;
    lighting.specular += indirectSpecular;
    const bool encode = (flags & EncodeSceneColor) != 0;
    float diffuseLoss = 0.0;
    if (debugView == 16) return PbrDiagnosticLuminance(diffuse + lighting.specular + emission).xxx;
    if (debugView == 22) return max(0.0, diffuse + lighting.specular + emission);
#if defined(SPECULAR) || defined(AMBIENT_SPECULAR)
    // Convert Skyrim's scene-output ceiling to linear units before adding lobes.
    float ceiling = max(0.0, ColourOutputClamp.x);
    if (encode && ceiling < 1.0)
        ceiling = ceiling <= 0.04045 ? ceiling / 12.92 : pow((ceiling + 0.055) / 1.055, 2.4);
    else if (encode)
        ceiling = 1.0 + (ceiling - 1.0) * (2.4 / 1.055);
    if (debugView == 18) diffuseLoss = PbrDiagnosticLuminance(max(0.0, diffuse - ceiling));
    diffuse = min(diffuse, ceiling);
    const float finalCeiling = ColourOutputClamp.z;
#else
    const float finalCeiling = ColourOutputClamp.x;
#endif
    const float3 linearOutput = max(0.0, diffuse + lighting.specular + emission) * exp2(sceneTuning.x);
    const float3 sceneOutput = encode ? PbrSceneColor(linearOutput) : linearOutput;
    if (debugView == 17) return PbrDiagnosticLuminance(sceneOutput).xxx;
    if (debugView == 23) return sceneOutput;
    const float peak = max(sceneOutput.r, max(sceneOutput.g, sceneOutput.b));
    float3 finalOutput = min(sceneOutput, finalCeiling);
    [branch] if (peak > finalCeiling && namedMaterial && extendedSurface &&
        NativePbrMaterialState.Load(25).x != 0) {
        finalOutput = sceneOutput * (max(0.0, finalCeiling) / max(peak, 1e-6));
    }
    // Smooth the last 20% before Skyrim's ceiling. Leave midtones and
    // adaptation to the preset. Apply one scale to all three channels.
    const float knee = (0.8 - 0.10 * eyeDark) * finalCeiling;
    [branch] if (enbCube && peak > knee && outputControls.x != 0) {
        const float headroom = max(1e-6, finalCeiling - knee);
        const float delta = peak - knee;
        finalOutput = sceneOutput * ((knee + headroom * delta / (headroom + delta)) / max(peak, 1e-6));
    }
    const float3 finalLoss = max(0.0, sceneOutput - finalOutput);
    if (debugView == 24) return finalLoss;
    if (debugView == 18) return float3(diffuseLoss, PbrDiagnosticLuminance(finalLoss), 0.0);
    if (debugView == 7) return peak > finalCeiling ? float3(1.0, 0.0, 1.0) : 0.0;
    // Keep the existing engine fade. Reserve the largest layer share once.
    ssrCoverage99*=1-saturate(max(layers99.x,max(coatWeight*layers99.y,water.weight*layers99.z)));
    if(timing99.z==9) return removedFill99/(.05+removedFill99);
    if(timing99.z==5) return sources99;
    if(timing99.z==3) return step(.0005,layers99);
    if(timing99.z==4) return saturate(travel99*3);
    if(timing99.z==2) return float3(field80.aoLoss,field80.ilCoverage,field80.skyLoss);
    if(timing99.z==1) return float3(saturate(8*hits99.x),saturate(8*hits99.y),1-saturate(hits99.x+hits99.y));
    return finalOutput;
}

