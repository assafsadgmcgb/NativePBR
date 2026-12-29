#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace NativePbr
{
    // Elements 1 through 27 of the material-state SRV, in shader order.
    using LightingValues = std::array<float, 108>;

    void InitializeLightingSettings();
    bool DynamicProbeRequested();
    unsigned ProbeTransitionMilliseconds();
    unsigned ProbeCaptureMilliseconds();
    bool ProbeReprojectionEnabled();
    unsigned SceneOutputPolicy();
    bool ForceManualBaseSrgb();
    bool SeparateVertexOcclusion();
    bool PreserveEnbShaders();
    void SetEnbStartupMode(bool detected, bool preserving);
    bool LamplighterMaterialRouteEnabled();
    enum class RouteStatus : std::uint8_t { missing, unsupported, needsEnb, waiting, validated, bound };
    void SetLamplighterRouteStatus(RouteStatus status);
    unsigned MaterialDebugView();
    bool MaterialPreviewBypassed();
    void RegisterLightingMenu(void (*log)(const char*));
    struct NifLayerPaths { std::string_view fuzz, coatColor, coatNormal, bentNormal; };
    struct MaterialMaps
    {
        std::string_view fuzz, coatColor, coatNormal, emissive, bentNormal, sky;
        std::array<std::string_view, 4> roomReflection{};
        float emissiveStrength = 1.f;
        bool enbExposure = false, enbIndirect = false, enbFilter = false;
        bool enbGgx = false, enbLamp = false, enbMaterials = false;
        bool enbAmbient = false, enbSky = false, enbIbl = false;
        unsigned daylight = 0;
        bool exteriorAA = false, expandedMeshLights = false;
        bool enbCube = false, authoredMipCurve = false;
        bool useNifEmissive = false;
        bool deriveFuzzWeight = false, deriveCoatWeight = false;
        unsigned inheritedEffects = 0, overriddenEffects = 0;
    };

    // Map paths reference this thread's settings snapshot until its next update.
    LightingValues GetLightingValues(std::string_view maskPath, MaterialMaps* maps = nullptr, std::string_view baseTexture = {}, NifLayerPaths nifLayers = {});
    struct PbrDrawDiagnostic
    {
        float materialScale;
        float resolvedScale;
        bool overrideScale;
        bool sceneEncoded;
        const char* baseDecode;
        unsigned inheritedEffects, overriddenEffects, missingMaps;
        unsigned roomRequested{}, roomBound{};
    };
    void ObserveMaterialDiagnostic(std::string_view mask, std::string_view base, std::string_view environment,
        unsigned technique, const char* state, float scale, float probeWeight, const char* reflection = "",
        const char* emission = "", const PbrDrawDiagnostic* pbr = nullptr);
    bool HasLightingAdjustment(const LightingValues& values, bool includeSurfaceLayers = true);
}

