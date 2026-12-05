#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace NativePbr
{
    // Elements 1 through 10 of the material-state SRV, in shader order.
    using LightingValues = std::array<float, 40>;

    void InitializeLightingSettings();
    bool DynamicProbeRequested();
    unsigned ProbeTransitionMilliseconds();
    bool MaterialPreviewBypassed();
    void RegisterLightingMenu(void (*log)(const char*));
    struct MaterialMaps
    {
        std::string_view fuzz, coatColor, coatNormal;
    };

    // Map paths reference this thread's settings snapshot until its next update.
    LightingValues GetLightingValues(std::string_view maskPath, MaterialMaps* maps = nullptr);
    bool HasLightingAdjustment(const LightingValues& values, bool includeSurfaceLayers = true);
}
