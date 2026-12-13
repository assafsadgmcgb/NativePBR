#include "DiffuseIrradiance.h"
#include "DiffuseIrradianceBytecode.h"

#include <array>

namespace NativePbr
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        constexpr std::array<GUID, 2> irradianceTags{
            GUID{0xe8f69ab1, 0x664a, 0x450e, {0x80,0x84,0xfa,0xb1,0x2f,0x61,0xfa,0x5c}},
            GUID{0xe8f69ab2, 0x664a, 0x450e, {0x80,0x84,0xfa,0xb1,0x2f,0x61,0xfa,0x5c}}};
        constexpr GUID incompatibleTag{0xe8f69ab3, 0x664a, 0x450e, {0x80,0x84,0xfa,0xb1,0x2f,0x61,0xfa,0x5c}};
        constexpr UINT faceSize = 8;
        constexpr UINT faces = 6;

        struct ComputeResources
        {
            ComPtr<ID3D11Device> device;
            std::array<ComPtr<ID3D11ComputeShader>, 2> shader;
            ComPtr<ID3D11SamplerState> sampler;
            ULONGLONG nextDispatch = 0;
        };
        thread_local ComputeResources compute;
    }

    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> GetDiffuseIrradiance(
        ID3D11DeviceContext* context, ID3D11Device* device, ID3D11ShaderResourceView* source, bool decode)
    {
        ComPtr<ID3D11ShaderResourceView> view;
        if (!source) return view;
        const auto& irradianceTag = irradianceTags[decode];
        UINT size = sizeof(ID3D11ShaderResourceView*);
        if (SUCCEEDED(source->GetPrivateData(irradianceTag, &size, view.GetAddressOf())) && view) return view;
        UINT incompatible = 0;
        size = sizeof(incompatible);
        if (SUCCEEDED(source->GetPrivateData(incompatibleTag, &size, &incompatible)) && incompatible) return {};
        if (context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return {};

        if (compute.device.Get() != device) {
            compute = {};
            compute.device = device;
        }
        const auto now = GetTickCount64();
        if (now < compute.nextDispatch) return {};
        const auto markIncompatible = [&] {
            constexpr UINT marker = 1;
            source->SetPrivateData(incompatibleTag, sizeof(marker), &marker);
        };
        D3D11_SHADER_RESOURCE_VIEW_DESC sourceView{};
        source->GetDesc(&sourceView);
        if (sourceView.ViewDimension != D3D11_SRV_DIMENSION_TEXTURECUBE) {
            markIncompatible();
            return {};
        }
        ComPtr<ID3D11Resource> resource;
        source->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (!resource || FAILED(resource.As(&texture))) return {};
        D3D11_TEXTURE2D_DESC sourceDesc{};
        texture->GetDesc(&sourceDesc);
        // Render targets are transient. A 1x1 cube can be an ENB marker.
        if ((sourceDesc.BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS)) != 0 ||
            (sourceDesc.Width >> sourceView.TextureCube.MostDetailedMip) < faceSize) {
            markIncompatible();
            return {};
        }

        ComPtr<ID3D11ComputeShader> previousShader;
        context->CSGetShader(&previousShader, nullptr, nullptr);
        if (previousShader) return {};

        auto& shader = compute.shader[decode];
        if (!shader &&
            FAILED(device->CreateComputeShader(decode ? diffuseIrradianceDecodeSrgb : diffuseIrradianceLinear,
                decode ? sizeof(diffuseIrradianceDecodeSrgb) : sizeof(diffuseIrradianceLinear), nullptr, &shader))) {
            return {};
        }
        if (!compute.sampler) {
            D3D11_SAMPLER_DESC desc{};
            desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
            desc.MaxAnisotropy = 1;
            if (FAILED(device->CreateSamplerState(&desc, &compute.sampler))) return {};
        }

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = faceSize;
        desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.ArraySize = faces;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        ComPtr<ID3D11Texture2D> output;
        ComPtr<ID3D11UnorderedAccessView> uav;
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        viewDesc.Format = desc.Format;
        viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        viewDesc.TextureCube.MipLevels = 1;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &output)) ||
            FAILED(device->CreateUnorderedAccessView(output.Get(), nullptr, &uav)) ||
            FAILED(device->CreateShaderResourceView(output.Get(), &viewDesc, &view))) return {};
        if (FAILED(source->SetPrivateDataInterface(irradianceTag, view.Get()))) return {};

        ComPtr<ID3D11ShaderResourceView> previousSource;
        ComPtr<ID3D11UnorderedAccessView> previousUav;
        ComPtr<ID3D11SamplerState> previousSampler;
        context->CSGetShaderResources(0, 1, &previousSource);
        context->CSGetUnorderedAccessViews(0, 1, &previousUav);
        context->CSGetSamplers(0, 1, &previousSampler);
        context->CSSetShader(shader.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 1, &source);
        context->CSSetSamplers(0, 1, compute.sampler.GetAddressOf());
        context->CSSetUnorderedAccessViews(0, 1, uav.GetAddressOf(), nullptr);
        context->Dispatch(1, 1, faces);
        context->CSSetUnorderedAccessViews(0, 1, previousUav.GetAddressOf(), nullptr);
        context->CSSetShaderResources(0, 1, previousSource.GetAddressOf());
        context->CSSetSamplers(0, 1, previousSampler.GetAddressOf());
        context->CSSetShader(nullptr, nullptr, 0);
        // Spread first-use filtering across frames in a newly loaded cell.
        compute.nextDispatch = now + 16;
        return view;
    }

    void InvalidateDiffuseIrradiance(ID3D11ShaderResourceView* source)
    {
        if (!source) return;
        for (const auto& tag : irradianceTags) source->SetPrivateData(tag, 0, nullptr);
    }
}
