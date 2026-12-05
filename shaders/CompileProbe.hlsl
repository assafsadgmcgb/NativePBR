#include "NativePBR.hlsli"

Texture2D<float4> BaseColor : register(t0);
Texture2D<float4> Orm : register(t1);
TextureCube<float4> DiffuseIrradiance : register(t2);
TextureCube<float4> SpecularEnvironment : register(t3);
Texture2D<float2> BrdfLut : register(t4);
SamplerState MaterialSampler : register(s0);
SamplerState EnvironmentSampler : register(s1);

cbuffer ProbeLighting : register(b0)
{
    float3 directionToLight;
    float environmentMipCount;
    float3 lightRadiance;
    float lightVisibility;
};

struct ProbeInput
{
    float2 uv : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float3 directionToView : TEXCOORD2;
};

float4 Main(ProbeInput input) : SV_Target0
{
    const float4 color = BaseColor.Sample(MaterialSampler, input.uv);
    PbrMaterial material = PbrMaterialFromOrm(color.rgb, Orm.Sample(MaterialSampler, input.uv).rgb);
    material.roughness = max(0.045, material.roughness);
    const float3 N = normalize(input.worldNormal);
    const float3 V = normalize(input.directionToView);
    const float3 L = normalize(directionToLight);
    const float NoV = saturate(dot(N, V));

    const PbrView view = PbrPrepareView(PbrFilteredAlphaSquared(material.roughness, ddx_fine(N), ddy_fine(N)), NoV);
    const float alpha = sqrt(view.alphaSquared);
    const float filteredRoughness = sqrt(alpha);
    PbrLighting lighting = (PbrLighting)0;
    PbrAccumulateDirect(lighting, material, view, N, N, 1.0, V, L,
        lightRadiance * (saturate(lightVisibility) / PbrPi), 0.0, 0.0);
    const float3 irradiance = DiffuseIrradiance.SampleLevel(EnvironmentSampler, N, 0).rgb;
    const float3 R = PbrDominantReflection(N, reflect(-V, N), alpha);
    const float lastMip = max(0.0, environmentMipCount - 1.0);
    const float footprintLod = SpecularEnvironment.CalculateLevelOfDetailUnclamped(EnvironmentSampler, R);
    const float lod = min(lastMip, max(filteredRoughness * lastMip, footprintLod));
    const float3 reflection = SpecularEnvironment.SampleLevel(EnvironmentSampler, R, lod).rgb;
    const float2 lut = BrdfLut.SampleLevel(EnvironmentSampler, float2(NoV, filteredRoughness), 0);
    const float3 compensation = PbrSpecularEnergyCompensation(material.f0, lut);
    const float3 weight = PbrEnvironmentWeight(material.f0, lut);
    const float3 diffuse = PbrDirectDiffuse(lighting, material)
        + irradiance * material.diffuseColor * (1.0 - weight) * material.occlusion;
    const float3 specular = lighting.specular * compensation
        + reflection * weight * PbrSpecularOcclusion(NoV, material.occlusion, filteredRoughness);
    return float4(diffuse + specular, color.a);
}
