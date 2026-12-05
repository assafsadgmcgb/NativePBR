#ifndef NATIVE_PBR_HLSLI
#define NATIVE_PBR_HLSLI

static const float PbrPi = 3.14159265359;

float3 PbrDecodeSrgb(float3 value)
{
    const float3 encoded = saturate(value);
    const float3 low = encoded / 12.92;
    const float3 high = pow((encoded + 0.055) / 1.055, 2.4);
    return lerp(low, high, step(0.04045, encoded));
}

struct PbrMaterial
{
    float3 baseColor;
    float3 f0;
    float3 diffuseColor;
    float roughness;
    float occlusion;
};

// baseColor is linear RGB. ORM uses linear R=AO, G=roughness, B=metallic.
PbrMaterial PbrMaterialFromOrm(float3 baseColor, float3 orm)
{
    PbrMaterial material;
    material.baseColor = saturate(baseColor);
    const float metallic = saturate(orm.b);
    material.roughness = saturate(orm.g);
    material.occlusion = saturate(orm.r);
    // Default dielectric IOR = 1.5, in air.
    material.f0 = lerp(float3(0.04, 0.04, 0.04), material.baseColor, metallic);
    material.diffuseColor = material.baseColor * (1.0 - metallic);
    return material;
}

float PbrFresnelFactor(float cosTheta)
{
    const float x = 1.0 - saturate(cosTheta);
    const float x2 = x * x;
    return x2 * x2 * x;
}

float PbrGgxDistributionTimesPi(float alphaSquared, float NoH)
{
    // Writing this as 1 - NoH^2 + NoH^2 * alpha^2 avoids cancellation near 1.
    const float NoH2 = NoH * NoH;
    const float denominator = (1.0 - NoH2) + NoH2 * alphaSquared;
    return alphaSquared / (denominator * denominator);
}

struct PbrView
{
    float NoV;
    float alphaSquared;
    float viewMask;
};

struct PbrLighting
{
    float3 diffuseIrradiance;
    float3 specular;
};

PbrView PbrPrepareView(float alphaSquared, float NoV)
{
    PbrView view;
    view.NoV = saturate(NoV);
    view.alphaSquared = alphaSquared;
    view.viewMask = sqrt(lerp(view.alphaSquared, 1.0, view.NoV * view.NoV));
    return view;
}

// Isotropic approximation of projected-space GGX filtering. Adding the kernel
// in projected space avoids over-broadening rough lobes near alpha = 1.
float PbrFilteredAlphaSquared(float roughness, float3 normalDx, float3 normalDy, float normalLengthSquared = 1.0)
{
    const float alpha = roughness * roughness;
    const float alphaSquared = alpha * alpha;
    const float geometryVariance = 0.125 * (dot(normalDx, normalDx) + dot(normalDy, normalDy));
    // Filtered RGB normals lose length when a footprint contains multiple
    // directions. Leave room for compression error on near-unit normals.
    const float textureVariance = 0.25 * max(0.0, 0.965 - normalLengthSquared);
    const float variance = max(geometryVariance, textureVariance);
    // Algebraically equivalent to projecting, adding variance, and unprojecting.
    // This form also preserves the alpha = 1 limit without dividing by zero.
    const float kernel = min(variance, 0.04) * (1.0 - alphaSquared);
    return (alphaSquared + kernel) / (1.0 + kernel);
}

float3 PbrNormalizedOrZero(float3 direction)
{
    return direction * rsqrt(max(dot(direction, direction), 1e-12));
}

struct PbrFuzz
{
    float3 tangent;
    float3 bitangent;
    float3 tint;
    float albedo;
    float scale;
    float shear;
};

PbrFuzz PbrPrepareFuzz(float weight, float roughness, float3 tint, float3 N, float3 V, float NoV)
{
    // Zeltner et al. 2022 multiple-scattering sheen, analytic LTC fit.
    // Fit coefficients: https://github.com/tizian/ltc-sheen
    PbrFuzz fuzz;
    const float x = NoV;
    const float y = clamp(roughness, 0.15, 1.0);
    const float sigma = y * (0.0206607 + 1.58491 * y) / (0.0379424 + y * (1.32227 + y));
    const float mean = y * (-0.193854 + y * (-1.14885 + y * (1.7932 - 0.95943 * y * y))) / (0.046391 + y);
    const float bias = y * (0.000654023 + (-0.0207818 + 0.119681 * y) * y) / (1.26264 + y * (y - 1.92021));
    const float deviation = (x - mean) / sigma;
    fuzz.albedo = weight * saturate(0.39894228 * exp(-0.5 * deviation * deviation) / sigma + bias);
    fuzz.scale = (2.58126 * x + 0.813703 * y) * y / (1.0 + x * (0.310327 * x + 2.60994 * y));
    fuzz.shear = sqrt(1.0 - x) * (y - 1.0) * y * y * y /
        (0.0000254053 + 1.71228 * x * (1.0 - y) + 1.34174 * y * y);
    const float3 tangent = V - N * x;
    const float3 axis = abs(N.z) < 0.99 ? float3(0, 0, 1) : float3(0, 1, 0);
    fuzz.tangent = PbrNormalizedOrZero(dot(tangent, tangent) > 1e-8 ? tangent : cross(axis, N));
    fuzz.bitangent = cross(N, fuzz.tangent);
    fuzz.tint = tint;
    return fuzz;
}

struct PbrCoat
{
    PbrView view;
    float3 normal;
    float3 tint;
    float weight;
    float f0;
};

// N, V and L must be normalized in the same space, with V/L pointing off the surface.
// lambertLight is linear incident radiance divided by pi, with attenuation and visibility.
void PbrAccumulateDirect(inout PbrLighting lighting, PbrMaterial material, PbrView view,
    float3 N, float3 meshNormal, float normalAlignment, float3 V, float3 L, float3 lambertLight,
    float microShadowStrength, float microShadowAperture, PbrFuzz fuzz = (PbrFuzz)0,
    float glint = 0.0, PbrCoat coat = (PbrCoat)0,
    float glintFocus = 25.0, float subsurface = 0.0)
{
    const float signedNoL = dot(N, L);
    const float NoL = saturate(signedNoL);
    const float meshNoL = dot(meshNormal, L);
    [branch] if (subsurface != 0.0) {
        const float back = saturate(-meshNoL);
        const float wrap = saturate((signedNoL + 0.35) / 1.35);
        const float scatter = subsurface > 0.0 ? 0.5 * back : 0.45 * max(0.0, wrap - NoL);
        lighting.diffuseIrradiance += lambertLight * (abs(subsurface) * scatter);
    }
    float3 transmission = (1.0 - fuzz.albedo).xxx;
    [branch] if (coat.weight > 0.0 && meshNoL > 0.0 && coat.view.NoV > 0.0) {
        const float coatNoL = saturate(dot(coat.normal, L));
        const float3 coatHalf = PbrNormalizedOrZero(V + L);
        const float coatNoH = saturate(dot(coat.normal, coatHalf));
        const float coatFresnel = lerp(coat.f0, 1.0, PbrFresnelFactor(saturate(dot(V, coatHalf))));
        const float alignment = saturate(dot(meshNormal, coat.normal));
        const float gCoat = saturate(meshNoL / max(coatNoL * alignment, 1e-12));
        float coatIrradiance = coatNoL * gCoat * (1.0 + gCoat * (1.0 - gCoat));
        [branch] if (microShadowStrength > 0.0)
            coatIrradiance *= lerp(1.0, saturate((coatNoL + 0.1) * microShadowAperture), microShadowStrength);
        const float coatLightMask = sqrt(lerp(coat.view.alphaSquared, 1.0, coatNoL * coatNoL));
        const float coatVisibility = 0.5 / max(coatNoL * coat.view.viewMask + coat.view.NoV * coatLightMask, 1e-7);
        lighting.specular += lambertLight * (coatIrradiance * (1.0 - fuzz.albedo) * coat.weight *
            coatFresnel * coatVisibility * PbrGgxDistributionTimesPi(coat.view.alphaSquared, coatNoH));
        const float throughView = (1.0 - coat.f0) * (1.0 - PbrFresnelFactor(coat.view.NoV));
        const float throughLight = (1.0 - coat.f0) * (1.0 - PbrFresnelFactor(coatNoL));
        transmission *= lerp(1.0, throughView * throughLight * coat.tint * coat.tint, coat.weight);
    }
    if (NoL <= 0.0 || meshNoL <= 0.0 || normalAlignment <= 0.0 || view.NoV <= 0.0) {
        return;
    }

    // Chiang, Li and Burley: transition smoothly to zero at the mesh horizon.
    const float g = saturate(meshNoL / max(NoL * normalAlignment, 1e-12));
    const float terminator = g * (1.0 + g * (1.0 - g));
    const float3 H = PbrNormalizedOrZero(V + L);
    const float NoH = saturate(dot(N, H));
    const float VoH = saturate(dot(V, H));
    const float fresnelFactor = PbrFresnelFactor(VoH);
    const float3 F = lerp(material.f0, 1.0, fresnelFactor);
    const float lightMask = sqrt(lerp(view.alphaSquared, 1.0, NoL * NoL));
    const float visibility = 0.5 / max(NoL * view.viewMask + view.NoV * lightMask, 1e-7);
    const float3 specular = PbrGgxDistributionTimesPi(view.alphaSquared, NoH) * visibility * F;
    float visibilityScale = NoL * terminator;
    [branch] if (microShadowStrength > 0.0) {
        // CS TruePBR micro-shadowing. AO controls the aperture available to direct light.
        const float microVisibility = saturate((NoL + 0.1) * microShadowAperture);
        visibilityScale *= lerp(1.0, microVisibility, microShadowStrength);
    }
    const float3 irradiance = lambertLight * visibilityScale;
    lighting.diffuseIrradiance += (1.0 - fresnelFactor) * irradiance * transmission;
    // The flake modulation fades out away from the specular lobe and leaves diffuse alone.
    const float glintLobe = saturate(1.0 - (1.0 - NoH) * glintFocus);
    lighting.specular += specular * irradiance * (transmission * (1.0 + glint * glintLobe));
    [branch] if (fuzz.albedo > 0.0) {
        const float3 w = float3(fuzz.scale * dot(L, fuzz.tangent) + fuzz.shear * NoL,
            fuzz.scale * dot(L, fuzz.bitangent), NoL);
        const float ltc = fuzz.scale / max(dot(w, w), 1e-5);
        lighting.specular += irradiance * (ltc * ltc * fuzz.albedo) * fuzz.tint;
    }
}

float3 PbrDominantReflection(float3 N, float3 mirrorDirection, float alpha)
{
    // Frostbite's dominant direction for the prefiltered GGX environment.
    const float smoothness = saturate(1.0 - alpha);
    const float mirrorWeight = smoothness * (sqrt(smoothness) + alpha);
    return lerp(N, mirrorDirection, mirrorWeight);
}

float3 PbrDirectDiffuse(PbrLighting lighting, PbrMaterial material)
{
    return lighting.diffuseIrradiance * material.diffuseColor * (1.0 - material.f0);
}

float3 PbrDiffuseOcclusion(float visibility, float3 diffuseColor)
{
    // Filament's multibounce AO approximation. Colored diffuse surfaces
    // recover some of the light reflected into their locally occluded areas.
    const float3 a = 2.0404 * diffuseColor - 0.3324;
    const float3 b = -4.7951 * diffuseColor + 0.6417;
    const float3 c = 2.7552 * diffuseColor + 0.6903;
    return saturate(max(visibility, ((visibility * a + b) * visibility + c) * visibility));
}

// Analytic fit to the two split-sum coefficients (Karis, Physically Based
// Materials on Mobile, derived from Lazarov's environment BRDF).
float2 PbrEnvironmentDfg(float NoV, float roughness)
{
    const float roughScale = 1.0 - roughness;
    const float lobe = min(roughScale * roughScale, exp2(-9.28 * NoV)) * roughScale
        + 0.0425 - 0.0275 * roughness;
    const float2 fit = float2(1.04 - 0.572 * roughness, -0.04 + 0.022 * roughness)
        + float2(-1.04, 1.04) * lobe;
    // Keep the white-conductor response while bounding the fitted Fresnel integral.
    const float energy = clamp(fit.x + fit.y, 1e-3, 1.0);
    const float grazing = clamp(fit.y, 0.0, energy);
    return float2(energy - grazing, grazing);
}

float3 PbrEnvironmentWeight(float3 f0, float2 dfg)
{
    // Fdez-Agüera's split-sum multiple scattering with average Schlick Fresnel.
    const float missingEnergy = 1.0 - clamp(dfg.x + dfg.y, 1e-3, 1.0);
    const float3 averageFresnel = f0 + (1.0 - f0) / 21.0;
    const float3 singleScatter = f0 * dfg.x + dfg.y;
    return saturate(singleScatter / (1.0 - missingEnergy * averageFresnel));
}

float PbrSpecularOcclusion(float NoV, float occlusion, float roughness)
{
    // Lagarde and de Rousiers, Moving Frostbite to PBR. Fully unoccluded
    // material stays fully visible, while the exponent uses GGX alpha.
    float result = occlusion;
    [branch] if (occlusion > 0.0 && occlusion < 1.0) {
        const float exponent = exp2(-16.0 * roughness * roughness - 1.0);
        const float visibility = max(0.0, NoV + occlusion);
        result = saturate(pow(visibility, exponent) + occlusion - 1.0);
    }
    return result;
}

float3 PbrSpecularEnergyCompensation(float3 f0, float2 dfg)
{
    // Scale plus bias gives the single-scattering response for F0 = 1.
    const float directionalAlbedo = clamp(dfg.x + dfg.y, 1e-3, 1.0);
    return 1.0 + f0 * (rcp(directionalAlbedo) - 1.0);
}

#endif
