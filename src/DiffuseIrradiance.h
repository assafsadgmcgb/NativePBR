#pragma once

#include <d3d11.h>
#include <wrl/client.h>

namespace NativePbr
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> GetDiffuseIrradiance(
        ID3D11DeviceContext* context, ID3D11Device* device, ID3D11ShaderResourceView* source, bool decode);

    void InvalidateDiffuseIrradiance(ID3D11ShaderResourceView* source);
}
