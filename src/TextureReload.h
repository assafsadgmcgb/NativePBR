#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <string_view>

namespace NativePbr
{
    enum class TextureColorSpace : std::uint8_t
    {
        preserve,
        linear,
        srgb
    };

    enum class MissingTexturePolicy { keepPrevious, useFallback };

    void MaintainTextureCache(void (*report)(const char*));
    void InitializeTextureReload(std::uintptr_t gameBase);

    // An empty result leaves the game's resource in use.
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ReloadTexture(
        ID3D11Device* device, std::string_view texturePath, DXGI_FORMAT originalFormat,
        TextureColorSpace colorSpace, bool cube, bool loadOnFirstUse = false,
        bool* loadedFromGameResource = nullptr, MissingTexturePolicy missing = MissingTexturePolicy::keepPrevious, bool immediateNamedMask = false);
}
