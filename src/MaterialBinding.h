#pragma once

#include <d3d11.h>
#include <cstdint>
#include <string_view>

namespace NativePbr
{
    enum class MaskLayout : std::uint32_t
    {
        none = 0,
        orm = 1,
        mro = 2,
        rmaos = 3
    };

    using LogFunction = void (*)(const char*);
    using PatchFunction = bool (*)(void**, void*, void*);

    MaskLayout MaskLayoutFromPath(std::string_view path);
    bool BindNamedMask(ID3D11DeviceContext* context, ID3D11ShaderResourceView* view,
        MaskLayout layout, bool decodeBaseSrgb = false, ID3D11ShaderResourceView* irradiance = nullptr);
    void RestoreNamedMask();
    void TagReplacementShader(ID3D11PixelShader* shader);
    bool MaterialTraceEnabled();
    void TagOriginalShaderId(ID3D11PixelShader* shader, const unsigned char* id);
    bool HasLampLightContract(ID3D11PixelShader* shader, std::uint32_t technique, bool* screenOnly=nullptr);
    bool OriginalShaderIdMatches(ID3D11PixelShader* shader, const unsigned char* id);
    bool HasReplacementTechnique(std::uint32_t technique);
    bool CanReplaceTechnique(std::uint32_t technique, ID3D11PixelShader* shader);
    bool CanRouteLampOverlay(std::uint32_t technique, ID3D11PixelShader* record, ID3D11PixelShader* bound);
    bool CanRouteLamplighterMaterial(std::uint32_t technique, ID3D11PixelShader* shader);
    enum class ShaderVariant : std::uint32_t { advanced, basic, dry };
    ID3D11PixelShader* ShaderForTechnique(ID3D11Device* device, std::uint32_t technique,
        ShaderVariant variant = ShaderVariant::advanced);
    bool InstallMaterialHooks(LogFunction log, PatchFunction patch);
}
