#include "MaterialBinding.cpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv)
{
    using namespace NativePbr;
    using Microsoft::WRL::ComPtr;
    const unsigned rotations = argc > 1 ? static_cast<unsigned>(std::strtoul(argv[1], nullptr, 10)) : 0;
    const unsigned iterations = argc > 2 ? static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10)) : 30000;
    if (!iterations) return 2;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
        &device, nullptr, &context))) return 3;

    const auto create = [&] {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 4; desc.MipLevels = 2; desc.ArraySize = 6;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.SampleDesc.Count = 1; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        ComPtr<ID3D11Texture2D> texture;
        ShaderView view;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture)) ||
            FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view))) std::abort();
        return view;
    };

    const auto target = create(), prior = create();
    for (unsigned step = 0; step < 6; ++step) {
        const unsigned id = (step + rotations) % 6;
        const char* mode = id % 3 == 0 ? "same" : id % 3 == 1 ? "mixed" : "changed";
        const bool roomOnly = id < 3;
        const size_t first = roomOnly ? firstRoomReflectionIndex : 0;
        const auto prebound = [&](size_t index) {
            return id % 3 == 0 || (id % 3 == 1 && index % 2 == 0);
        };
        ShaderViews views{};
        context->ClearState();
        for (size_t n = first; n < textureSlots.size(); ++n) {
            views[n] = target;
            context->PSSetShaderResources(textureSlots[n], 1, prebound(n) ? target.GetAddressOf() : prior.GetAddressOf());
        }
        const auto bind = [&] {
            if (!BindMaterialState(context.Get(), device.Get(), {}, views, {})) std::abort();
        };
        const auto verify = [&](bool active) {
            for (size_t n = first; n < textureSlots.size(); ++n) {
                ShaderView view;
                context->PSGetShaderResources(textureSlots[n], 1, view.GetAddressOf());
                if (view.Get() != (active || prebound(n) ? target.Get() : prior.Get())) std::abort();
            }
        };
        bind(); verify(true);
        RestoreNamedMask(); verify(false);
        for (unsigned j = 0; j < 1500; ++j) {
            bind(); RestoreNamedMask();
        }

        const auto start = std::chrono::steady_clock::now();
        for (unsigned j = 0; j < iterations; ++j) {
            bind(); RestoreNamedMask();
        }
        const auto duration = std::chrono::steady_clock::now() - start;
        const auto nanoseconds = std::chrono::duration<double, std::nano>(duration).count();
        verify(false);
        std::printf("%s,%s,%.3f\n", roomOnly ? "room4" : "all18", mode, nanoseconds / iterations);
    }
    return 0;
}
