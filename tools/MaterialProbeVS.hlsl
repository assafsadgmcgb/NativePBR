#define ENVMAP
#define SPECULAR
#define VC
#include "../vendor/aers/Lighting/include/Defines.h"
#include "../vendor/aers/Lighting/include/InputOutput.h"

VS_OUTPUT Main(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = (VS_OUTPUT)0;
    const float2 uv = float2((vertex << 1) & 2, vertex & 2);
    output.ProjVertexPos = float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1);
    output.TexCoords = uv;
    output.TangentWorldTransform0 = float3(1, 0, 0);
    output.TangentWorldTransform1 = float3(0, 1, 0);
    output.TangentWorldTransform2 = float3(0, 0, 1);
    output.TangentViewTransform0 = output.TangentWorldTransform0;
    output.TangentViewTransform1 = output.TangentWorldTransform1;
    output.TangentViewTransform2 = output.TangentWorldTransform2;
    output.ViewDirectionVec = float3(0, 0, 1);
    output.WorldVertexPos.w = 1;
    output.PreviousWorldVertexPos.w = 1;
    output.VertexColor = 1;
    return output;
}

VS_OUTPUT VaryingReflection(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    output.ViewDirectionVec.x = 8.0 * (output.TexCoords.x - 0.5);
    return output;
}

VS_OUTPUT ReflectionProfile(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    output.ViewDirectionVec.xy = 2.0 * output.TexCoords.xy - 1.0;
    return output;
}

VS_OUTPUT GrazingView(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    output.ViewDirectionVec = float3(2, 0, 1);
    return output;
}

VS_OUTPUT VaryingNormal(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    output.TangentWorldTransform0.z = 70.0 * (output.TexCoords.x - 0.5);
    output.TangentViewTransform0 = output.TangentWorldTransform0;
    return output;
}

VS_OUTPUT TintedVertex(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    output.VertexColor.rgb = float3(0.25, 0.125, 0.0625);
    return output;
}

VS_OUTPUT BlackVertex(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    output.VertexColor.rgb = 0.0;
    return output;
}

VS_OUTPUT SurfaceLayersVertex(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    output.TexCoords = float2(0.5, 1.5) / 192.0;
    output.WorldSpaceVertexPos = float3(0, 0.62 / 0.30, 0);
    output.TangentWorldTransform0.z = 0.6;
    output.TangentWorldTransform2.z = 0.8;
    return output;
}

VS_OUTPUT RainRippleVertex(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = Main(vertex);
    // Match the first rain cell's center plus a radial offset within the wave.
    const float3 p = frac(11.0.xxx * 0.1031);
    const float3 mixed = p + dot(p, p.yzx + 33.33);
    const float randomY = frac((mixed.x + mixed.y) * mixed.z);
    output.WorldSpaceVertexPos = float3(1.9, 5.0 * (0.25 + 0.5 * randomY), 0);
    output.ViewDirectionVec = float3(0.4, 0, 1);
    return output;
}

VS_OUTPUT UnresolvedFlakes(uint vertex : SV_VertexID)
{
    VS_OUTPUT output = SurfaceLayersVertex(vertex);
    output.TexCoords = Main(vertex).TexCoords * 4.0;
    return output;
}
