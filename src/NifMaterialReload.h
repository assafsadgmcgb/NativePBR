#pragma once

#include <array>
#include <string>
#include <string_view>

namespace NativePbr
{
    struct NifMaterial
    {
        // Base color, normal, environment cubemap, and environment mask.
        std::array<std::string, 4> paths;
        float scale = 1.0f;
        bool environmentMap = false;
    };

    void ObserveOpenedNif(void* file) noexcept;
    void InitializeNifMaterialReload();
    bool HasNifMaterialOverrides();
    bool SameTexturePath(std::string_view first, std::string_view second);

    // The result is valid until the next lookup on the calling thread.
    const NifMaterial* FindReloadedNifMaterial(
        const std::array<std::string_view, 4>& livePaths, float liveScale);
}
