#if defined(NATIVEPBR_BASIC)
static const bool PbrAdvancedFeatures = false;
#else
static const bool PbrAdvancedFeatures = true;
#endif

Texture2D<float4> NativePbrCoatNormalMap : register(t116);
Texture2D<float4> NativePbrCoatColorMap : register(t117);
Texture2D<float4> NativePbrFuzzMap : register(t118);
Buffer<float> NativePbrRainClock : register(t119);
Buffer<uint4> NativePbrMaterialState : register(t122);

Texture2D<float4> NativePbrLiveDiffuse : register(t123);
Texture2D<float4> NativePbrLiveNormal : register(t124);
TextureCube<float4> NativePbrLiveEnvironment : register(t125);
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

float4 SampleEnvironmentMask(float2 uv, uint namedLayout, uint flags)
{
    float4 result;
    [branch] if (namedLayout != 0 || (flags & LiveMask) != 0) {
        result = NativePbrLinearMask.Sample(EnvMaskSampler, uv);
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

float4 SampleLiveNormal(float2 uv, uint flags)
{
    float4 value;
    [branch] if ((flags & LiveNormal) != 0) {
        value = NativePbrLiveNormal.Sample(NormalSampler, uv);
    } else {
        value = TexNormalSampler.Sample(NormalSampler, uv);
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

float LiveEnvironmentScale(uint4 state, uint flags)
{
    return (flags & LiveEnvScale) != 0 ? asfloat(state.w) : EnvmapData.x;
}

float LiveEnvironmentMaskPresent(uint flags)
{
    if ((flags & DisableMask) != 0) return 0;
    return (flags & LiveMask) != 0 ? 1 : EnvmapData.y;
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
    float3 reflection, float3 vertexNormal, float3 normalDx, float3 normalDy, float2 uv,
    float normalLengthSquared, float4 shadowMask, int lightCount, int shadowCount, float3x3 tangentBasis, float specularMask, uint4 state, uint flags)
{
    float4 sceneTuning = float4(0.0, 1.0, 0.0, 1.0);
    float4 surfaceTuning = float4(0.0, 1.0, 1.0, 1.0);
    float4 extraTuning = 0.0;
    [branch] if ((flags & LiveLighting) != 0) {
        sceneTuning = asfloat(NativePbrMaterialState.Load(1));
        surfaceTuning = asfloat(NativePbrMaterialState.Load(2));
        extraTuning = asfloat(NativePbrMaterialState.Load(3));
    }
    // CS #3336 separates baked darkness from vertex tint. A zero reduction
    // preserves the authored RGB exactly, including black vertices.
    [branch] if (extraTuning.y > 0.0) {
        const float vertexVisibility = max(vertexColor.r, max(vertexColor.g, vertexColor.b));
        const float3 tint = vertexVisibility > 0.0 ? vertexColor / max(vertexVisibility, 1e-8) : 1.0;
        vertexColor = lerp(vertexColor, tint, extraTuning.y);
    }
    PbrMaterial material = PbrMaterialFromOrm(baseColor * vertexColor, orm);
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
    [branch] if ((flags & LightingExtension) != 0 || specularMask != 1.0)
        material.f0 = lerp((baseF0 * saturate(specularMask)).xxx, material.baseColor, saturate(orm.b));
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
    [branch] if (PbrAdvancedFeatures && (flags & SurfaceLayers) != 0) {
        const float3 layers = asfloat(NativePbrMaterialState.Load(4).xyz);
        const float wet = extraTuning.z * rainExposure * lerp(0.35, 1.0, saturate(0.55 + meshNormal.z)) *
            lerp(0.35, 1.0, material.occlusion);
        material.diffuseColor *= lerp(1.0, 0.72, wet);
        material.roughness = lerp(material.roughness, min(material.roughness, 0.19), wet);
        const float3 rainPosition = position + CurrentPosAdjust.xyz;
#if defined(DRAW_IN_WORLDSPACE)
        const float upward = smoothstep(0.82, 0.99, meshNormal.z);
        const float puddle = rainDetail.y * upward * wet;
        [branch] if (puddle > 0.0) {
            N = PbrNormalizedOrZero(lerp(N, float3(0.0, 0.0, 1.0), puddle));
            material.roughness = lerp(material.roughness, min(0.075, material.roughness), puddle);
        }
        [branch] if (rainDetail.x > 0.0)
            N = PbrRainDrops(N, rainPosition, rainDetail.x * upward * rainExposure);
        if (rainDetail.x > 0.0 || puddle > 0.0) reflection = reflect(-V, N);
#endif
        [branch] if (extraTuning.w > 0.0) {
            N = PbrRainNormal(N, meshNormal, rainPosition, extraTuning.w * rainExposure);
            reflection = reflect(-V, N);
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
        microShadowAperture = rsqrt(1.0000001 - material.occlusion);
    }
    const float specularAO = saturate(lerp(1.0, material.occlusion, surfaceTuning.w));
    material.occlusion = saturate(lerp(1.0, material.occlusion, surfaceTuning.z));
    const PbrView view = PbrPrepareView(
        PbrFilteredAlphaSquared(material.roughness, normalDx, normalDy, normalLengthSquared), dot(N, V));
    const float alpha = sqrt(view.alphaSquared);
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
    const float strength = ((flags & LiveEnvScale) != 0 ? asfloat(state.w) : EnvmapData.x) * MaterialData.x;
    const bool liveEnvironment = (flags & LiveEnvironment) != 0;
    const bool useCube = (flags & UseSceneEnvironment) == 0;
    const bool useReflection = strength > 0.0 && sceneTuning.y > 0.0;
    const bool legacyCube = (flags & (DecodeEnvironment | LegacyEnvironment)) != 0;
    const bool collectPointBounce = useReflection && useCube &&
        legacyCube && sceneTuning.w > 0.0;
    float3 environmentDirection = reflection;
    float reflectionFootprintLod = 0.0;
    [branch] if (useReflection && useCube) {
        environmentDirection = PbrDominantReflection(N, reflection, alpha);
        // The normal-map variance is already included in the GGX roughness.
        // Use only the mesh and view footprint for cubemap minification.
        const float3 meshReflection = reflect(-V, meshNormal);
        [branch] if (liveEnvironment) {
            reflectionFootprintLod =
                NativePbrLiveEnvironment.CalculateLevelOfDetailUnclamped(EnvSampler, meshReflection);
        } else {
            reflectionFootprintLod = TexEnvSampler.CalculateLevelOfDetailUnclamped(EnvSampler, meshReflection);
        }
    }
    const float normalAlignment = saturate(dot(meshNormal, N));
    PbrLighting lighting = (PbrLighting)0;
    float3 localPointField = 0.0;

    [branch] if (sunVisibility != 0.0 && any(DirLightColor.xyz != 0.0)) {
        PbrAccumulateDirect(lighting, material, view, N, meshNormal, normalAlignment, V,
            PbrNormalizedOrZero(DirLightDirection.xyz), DirLightColor.xyz * sunVisibility,
            microShadowStrength, microShadowAperture, fuzz, glint, coat, glintFocus, PbrAdvancedFeatures ? lightingDetail.z : 0.0);
    }
    [loop] for (int light = 0; light < lightCount; ++light) {
        const float4 pointPosition = PointLightPosition[light];
        if (pointPosition.w <= 0.0) {
            continue;
        }
        const float3 direction = pointPosition.xyz - position;
        const float distanceSquared = dot(direction, direction);
        const float radiusSquared = max(1e-12, pointPosition.w * pointPosition.w);
        if (distanceSquared >= radiusSquared) {
            continue;
        }
        float visibility = 1.0;
#if defined(SHADOW_DIR) || defined(DEFSHADOW)
        if (light < shadowCount) {
            const int index = clamp((int)ShadowLightMaskSelect[light], 0, 3);
            visibility = shadowMask[index];
        }
#endif
        const float attenuation = saturate(1.0 - distanceSquared / radiusSquared);
        [branch] if (collectPointBounce) {
            // Nearby point lights also illuminate surrounding surfaces. Use a
            // small residual under direct shadow to approximate that bounce.
            localPointField += max(0.0, PointLightColor[light].rgb) * (attenuation * lerp(0.15, 1.0, visibility));
        }
        if (visibility == 0.0) {
            continue;
        }
        const float3 L = direction * rsqrt(max(1e-12, distanceSquared));
        PbrAccumulateDirect(lighting, material, view, N, meshNormal, normalAlignment, V, L,
            PointLightColor[light].rgb * (attenuation * visibility), microShadowStrength, microShadowAperture, fuzz, glint, coat, glintFocus, PbrAdvancedFeatures ? lightingDetail.z : 0.0);
    }
    float3 diffuse = PbrDirectDiffuse(lighting, material) + material.baseColor * EmitColor.rgb;
    material.roughness = sqrt(alpha);
    // Approximate the broad GGX multiple-scattering lobe with the accumulated
    // cosine-weighted irradiance. Its Fresnel factor fades this contribution
    // where the grazing single-scatter reflection is already strong.
    // The split-sum fit's scale and bias sum to 1 - 0.55 * roughness.
    const float3 multiScatter = (0.55 * material.roughness) * material.f0 * material.f0;
    lighting.specular += lighting.diffuseIrradiance * multiScatter;
    lighting.specular *= surfaceTuning.y;
    const bool diffuseAmbient = material.occlusion > 0.0 && (any(material.diffuseColor > 0.0) || fuzz.albedo > 0.0);
    const float horizon = saturate(1.0 + dot(reflection, meshNormal));
    const bool specularAmbient = useReflection && horizon > 0.0 && specularAO > 0.0;
    [branch] if (diffuseAmbient || specularAmbient) {
        const float2 dfg = PbrEnvironmentDfg(view.NoV, material.roughness);
        const float3 weight = PbrEnvironmentWeight(material.f0, dfg);
        const float3 constantAmbient = float3(DirectionalAmbient[0].w, DirectionalAmbient[1].w,
            DirectionalAmbient[2].w) + IBLParams.yzw * IBLParams.x;
        const float3 ambient = mul((float3x3)DirectionalAmbient, N) + constantAmbient;
        uint width = 0, height = 0, mipCount = 0;
        const bool useDiffuseProbe = useCube && strength > 0.0 && (flags & DiffuseProbe) != 0;
        const bool useLegacyDiffuseProbe = strength > 0.0 && (flags & LegacyDiffuseProbe) != 0;
        [branch] if (diffuseAmbient) {
            float3 irradiance = ambient;
            [branch] if (useDiffuseProbe) {
                // At GGX roughness 1 the reflected directions have a uniform
                // PDF. The baker's cosine weighting produces irradiance / pi.
                // SampleLevel clamps to the last exposed mip of the cube.
                const float3 probeIrradiance = SamplePbrEnvironment(N, 15.0, liveEnvironment);
                irradiance = lerp(max(0.0, ambient), max(0.0, probeIrradiance), saturate(strength));
            } else {
                [branch] if (useLegacyDiffuseProbe) {
                    const float4 probe = NativePbrLegacyDiffuseIrradiance.SampleLevel(EnvSampler, N, 0);
                    const float sceneLuminance = dot(max(0.0, ambient), float3(0.2126, 0.7152, 0.0722));
                    const float blend = 0.5 * saturate(strength) * saturate(12.5 * probe.a);
                    irradiance = lerp(ambient, probe.rgb * sceneLuminance, blend);
                }
            }
            [branch] if (probeDiffuseStrength > 0.0 && (flags & DynamicProbe) != 0) {
                // The widest probe mip approximates low-frequency incident light.
                // Use the mesh normal and preserve the static field at low confidence.
                const float4 captured = NativePbrSceneProbe.SampleLevel(EnvSampler, meshNormal, 5.0);
                const float3 luma = float3(0.2126, 0.7152, 0.0722);
                const float3 estimate = probeGain * max(0.0, captured.rgb) / max(captured.a, 1e-4);
                const float limit = 0.08 + 2.0 * dot(max(0.0, irradiance), luma) +
                    0.25 * dot(max(0.0, lighting.diffuseIrradiance), luma);
                const float scale = min(1.0, limit / max(dot(estimate, luma), 1e-4));
                const float confidence = smoothstep(0.05, 0.65, captured.a);
                irradiance = lerp(irradiance, estimate * scale, 0.65 * probeDiffuseStrength * confidence * probeOpacity);
            }
#if defined(CHARACTER_LIGHT)
            // Skyrim's optional camera fill belongs to the diffuse lobe.
            const float secondary = saturate(dot(float2(0.164399, -0.986394), N.yz));
            const float fill = view.NoV * CharacterLightParams.x + secondary * CharacterLightParams.y;
            const float noise = TexProjectedNoiseSampler.Sample(ProjectedNoiseSampler, float2(1, 1)).x;
            irradiance += fill * clamp(CharacterLightParams.z * noise, 0.0, CharacterLightParams.w);
#endif
            diffuse += max(0.0, irradiance) * (material.diffuseColor * (1.0 - weight) *
                (1.0 - fuzz.albedo) * coatTransmission + fuzz.tint * fuzz.albedo) *
                PbrDiffuseOcclusion(material.occlusion, material.diffuseColor) * indirectVisibility;
        }
        [branch] if (specularAmbient) {
            [branch] if (liveEnvironment) {
                NativePbrLiveEnvironment.GetDimensions(0, width, height, mipCount);
            } else if (useCube) {
                TexEnvSampler.GetDimensions(0, width, height, mipCount);
            }
            float3 radiance = 0.0;
            float3 coatRadiance = 0.0;
            float3 coatRay = reflection;
            float coatSceneWeight = 0.0;
            float3 coatBounce = 0.0;
            [branch] if (coatWeight > 0.0) coatRay = PbrDominantReflection(coat.normal, reflect(-V, coat.normal), coatAlpha);
            float sceneWeight = 0.0;
            bool blackMarker = false;
            // Skyrim's legacy environment map is modulated by local lighting.
            // Approximate some first-bounce radiance from the existing shadowed
            // irradiance when a rough reflection has no matching scene probe.
            const float3 localBounce = 0.18 * max(0.0, lighting.diffuseIrradiance);
            float3 legacyBounce = 0.0;
            [branch] if (mipCount > 0) {
                const float lastMip = float(mipCount - 1);
                const float lod = min(lastMip, max(material.roughness * lastMip, reflectionFootprintLod));
                radiance = SamplePbrEnvironment(environmentDirection, lod, liveEnvironment);
                blackMarker = width == 1 && height == 1 && all(radiance == 0.0);
                [branch] if (coatWeight > 0.0 && !blackMarker) {
                    const float coatLod = min(lastMip, max(coatRoughness * lastMip, reflectionFootprintLod));
                    coatRadiance = SamplePbrEnvironment(coatRay, coatLod, liveEnvironment);
                }
                // Legacy LDR environment art arrives through UNORM views. HDR
                // and hardware-decoded sRGB views already return linear light.
                [branch] if ((flags & DecodeEnvironment) != 0) {
                    radiance = PbrDecodeSrgb(radiance);
                    [branch] if (coatWeight > 0.0) coatRadiance = PbrDecodeSrgb(coatRadiance);
                }
                [branch] if (legacyCube) {
                    // Fade uncalibrated static reflection art in dark cells.
                    // Use the direction-independent ambient term so the
                    // cubemap retains its angular contrast and material tint.
                    const float3 ambientFloor = max(0.0, constantAmbient);
                    const float3 lumaWeights = float3(0.2126, 0.7152, 0.0722);
                    const float3 roomBounce = min(0.18 * localPointField * sceneTuning.w, ambientFloor);
                    const float referenceLuma = max(0.08, dot(ambientFloor, lumaWeights));
                    const float reflectedLuma = dot(ambientFloor + localBounce + roomBounce, lumaWeights);
                    const float legacyScale = min(1.75, reflectedLuma / referenceLuma);
                    radiance *= legacyScale;

                    // Keep authored directional contrast on smooth surfaces.
                    // The scene field takes over as reflections become broad.
                    sceneWeight = smoothstep(0.35, 1.0, material.roughness);
                    [branch] if (coatWeight > 0.0) {
                        coatRadiance *= legacyScale;
                        coatSceneWeight = smoothstep(0.35, 1.0, coatRoughness);
                    }
                    if (!blackMarker) {
                        // The static cube describes the reflection pattern. Nearby
                        // lamps also light the room, including when the metal's
                        // direct GGX lobe misses the viewer. Add that broad field
                        // to the cube without amplifying it by large NIF scales.
                        const float3 incidentBounce = min(0.25 * localPointField * sceneTuning.w + localBounce,
                            ambientFloor + 0.12);
                        const float3 bounce = incidentBounce / max(1.0, strength);
                        legacyBounce = bounce * lerp(0.25, 1.0, alpha);
                        [branch] if (coatWeight > 0.0) coatBounce = bounce * lerp(0.25, 1.0, coatAlpha);
                    }
                }
            }
            // Test the original sample before dark-scene attenuation so a
            // colored constant cube cannot be mistaken for an ENB marker.
            [branch] if (mipCount == 0 || blackMarker) {
                // A loose NIF can enable envmapping without supplying a cube.
                // Approximate only the low-frequency incident field in that case.
                sceneWeight = 1.0;
                coatSceneWeight = 1.0;
            }
            [branch] if (sceneWeight > 0.0) {
                const float3 fallbackDirection = useCube
                    ? environmentDirection : PbrDominantReflection(N, reflection, alpha);
                const float3 sceneRadiance = max(0.0, mul((float3x3)DirectionalAmbient, fallbackDirection)
                    + constantAmbient);
                radiance = lerp(radiance, sceneRadiance + localBounce * alpha, sceneWeight);
            }
            [branch] if (coatWeight > 0.0 && coatSceneWeight > 0.0) {
                const float3 coatScene = max(0.0, mul((float3x3)DirectionalAmbient, coatRay) + constantAmbient);
                coatRadiance = lerp(coatRadiance, coatScene + localBounce * coatAlpha, coatSceneWeight);
            }
            float3 reflectedLight = (radiance + legacyBounce) * strength;

            [branch] if ((flags & DynamicProbe) != 0 && probeSpecularWeight > 0.0) {
                const float3 ray = useCube ? environmentDirection : PbrDominantReflection(N, reflection, alpha);
                const float4 probe = NativePbrSceneProbe.SampleLevel(EnvSampler, ray, material.roughness * 5.0);
                // RGB is premultiplied by coverage. Unseen directions retain the authored reflection.
                const float blend = 0.5 * probeSpecularWeight * probeOpacity;
                reflectedLight = (1.0 - blend * saturate(probe.a)) * reflectedLight + (blend * strength * probeGain) * probe.rgb;

            }
            // Add a low-frequency ambient field with a bounded weight so a dim
            // static cube can respond without relying on a multiplier alone.
            float3 fill = 0.0;
            [branch] if (sceneTuning.z > 0.0) {
                fill = max(0.0, ambient + localBounce) * (0.5 * sceneTuning.z * saturate(strength));
                reflectedLight += fill;

            }
            float3 environmentSpecular = reflectedLight * weight * coatTransmission *
                PbrSpecularOcclusion(view.NoV, specularAO, material.roughness);
            [branch] if (coatWeight > 0.0) {
                float3 coatLight = (coatRadiance + coatBounce) * strength;
                [branch] if ((flags & DynamicProbe) != 0 && probeSpecularWeight > 0.0) {
                    const float4 coatProbe = NativePbrSceneProbe.SampleLevel(EnvSampler, coatRay, coatRoughness * 5.0);
                    const float blend = 0.5 * probeSpecularWeight * probeOpacity;
                    coatLight = lerp(coatLight, (strength * probeGain) * coatProbe.rgb + (1.0 - saturate(coatProbe.a)) * coatLight, blend);
                }
                coatLight += fill;
                const float3 coatReflectance = PbrEnvironmentWeight(coat.f0.xxx,
                    PbrEnvironmentDfg(coat.view.NoV, coatRoughness));
                environmentSpecular += coatLight * coatReflectance *
                    (coatWeight * PbrSpecularOcclusion(coat.view.NoV, specularAO, coatRoughness));
            }
            lighting.specular += environmentSpecular * (sceneTuning.y * horizon * horizon) * (1.0 - fuzz.albedo) * indirectVisibility;
        }
    }
    const bool encode = (flags & EncodeSceneColor) != 0;
#if defined(SPECULAR) || defined(AMBIENT_SPECULAR)
    // Convert Skyrim's scene-output ceiling to linear units before adding lobes.
    float ceiling = max(0.0, ColourOutputClamp.x);
    if (encode && ceiling < 1.0)
        ceiling = ceiling <= 0.04045 ? ceiling / 12.92 : pow((ceiling + 0.055) / 1.055, 2.4);
    else if (encode)
        ceiling = 1.0 + (ceiling - 1.0) * (2.4 / 1.055);
    diffuse = min(diffuse, ceiling);
    const float finalCeiling = ColourOutputClamp.z;
#else
    const float finalCeiling = ColourOutputClamp.x;
#endif
    const float3 linearOutput = max(0.0, diffuse + lighting.specular) * exp2(sceneTuning.x);
    return min(encode ? PbrSceneColor(linearOutput) : linearOutput, finalCeiling);
}
