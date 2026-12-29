#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>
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
        bool hairTint = false;
        std::string emissivePath;
    };

    struct InspectedNifMaterial
    {
        std::string shape;
        std::uint32_t blockIndex;
        NifMaterial material;
    };

    struct NifMaskOverride
    {
        std::uint32_t blockIndex;
        std::string mask;
    };

    bool PatchNifMasks(const std::wstring& input, const std::wstring& output,
        const std::vector<NifMaskOverride>& edits);
    std::optional<std::vector<InspectedNifMaterial>> InspectNifMaterials(const std::wstring& path);
    void ObserveOpenedNif(void* file) noexcept;
    using CacheLog = void (*)(const char*);
    void InitializeNifMaterialReload(void (*maintenance)(CacheLog) = nullptr, CacheLog report = nullptr);
    bool HasNifMaterialOverrides();
    bool SameTexturePath(std::string_view first, std::string_view second);

    // The result is valid until the next lookup on the calling thread.
    const NifMaterial* FindReloadedNifMaterial(
        const std::array<std::string_view, 4>& livePaths, float liveScale, std::string_view liveEmissivePath);
}
