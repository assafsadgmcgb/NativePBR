#include "../src/MaterialBinding.cpp"
#include <cassert>
#include <chrono>
#include <filesystem>

int wmain(int argc, wchar_t** argv)
{
    using namespace NativePbr;
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    assert(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, &context)));
    auto cube = [&] {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = d.Height = 4; d.MipLevels = 2; d.ArraySize = 6;
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        ComPtr<ID3D11Texture2D> texture;
        ShaderView view;
        assert(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &texture)));
        assert(SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)));
        return view;
    };
    auto prior = cube(), room = cube(), external = cube();
    ShaderViews views{};
    for (UINT i = 0; i < 4; ++i) {
        context->PSSetShaderResources(107+i, 1, prior.GetAddressOf());
        views[firstRoomReflectionIndex+i] = room;
    }
    assert(BindMaterialState(context.Get(), device.Get(), {}, views, {}));
    auto verify = [&](UINT i, ID3D11ShaderResourceView* expected) {
        ShaderView current;
        context->PSGetShaderResources(107+i, 1, &current);
        assert(current.Get() == expected);
    };
    for (UINT i = 0; i < 4; ++i) verify(i, room.Get());
    context->PSSetShaderResources(108, 1, external.GetAddressOf());
    RestoreNamedMask();
    for (UINT i = 0; i < 4; ++i) verify(i, i == 1 ? external.Get() : prior.Get());
    std::puts("PASS: t107-t110 installed and restored; subsequent external t108 preserved.");
    // Same-view slots are not taken into ownership; a mixed contiguous range
    // writes only the changed subranges. A later external set must survive.
    const auto roomBit = [](UINT slot) { return 1u << (slot - firstResourceSlot); };
    const auto roomMask = roomBit(107) | roomBit(108) | roomBit(109) | roomBit(110);
    context->PSSetShaderResources(107, 1, room.GetAddressOf());
    context->PSSetShaderResources(109, 1, room.GetAddressOf());
    assert(BindMaterialState(context.Get(), device.Get(), {}, views, {}));
    assert((binding.resourceSlots & roomMask) == (roomBit(108) | roomBit(110)));
    for (UINT i = 0; i < 4; ++i) verify(i, room.Get());
    context->PSSetShaderResources(107, 1, external.GetAddressOf());
    context->PSSetShaderResources(108, 1, external.GetAddressOf());
    RestoreNamedMask();
    verify(0, external.Get());
    verify(1, external.Get());
    verify(2, room.Get());
    verify(3, prior.Get());
    for (UINT i = 0; i < 4; ++i) context->PSSetShaderResources(107 + i, 1, room.GetAddressOf());
    assert(BindMaterialState(context.Get(), device.Get(), {}, views, {}));
    assert((binding.resourceSlots & roomMask) == 0);
    RestoreNamedMask();
    for (UINT i = 0; i < 4; ++i) verify(i, room.Get());
    std::puts("PASS: mixed contiguous writes only changed slots; no ownership or restore for already-bound views.");
    LightingValues switches{};
    switches[63] = 1.f;
    assert(!WantsRoomCubemapBindings(switches));  // scene reflection zero
    switches[1] = 1.f;
    assert(WantsRoomCubemapBindings(switches));   // unknown game scale: leave it alone
    switches[39] = 1.f;
    assert(!WantsRoomCubemapBindings(switches));  // explicit zero override
    switches[39] = 1.25f;
    assert(WantsRoomCubemapBindings(switches));
    switches[63] = 0.f;
    assert(!WantsRoomCubemapBindings(switches));
    std::puts("PASS: only explicit runtime reflection-off gates bypass room cubemap bindings.");

    // Regression: same SRV and separately-created alias SRVs must not schedule
    // CopyResource or install a self/alias reference. Distinct textures still copy.
    {
        const D3D11_TEXTURE2D_DESC td{1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS,
            {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const std::uint32_t pixels[] = {0xff112233u, 0xff987654u};
        D3D11_SUBRESOURCE_DATA init0{&pixels[0], 4, 0}, init1{&pixels[1], 4, 0};
        ComPtr<ID3D11Texture2D> a, b, staging;
        assert(SUCCEEDED(device->CreateTexture2D(&td, &init0, a.GetAddressOf())));
        assert(SUCCEEDED(device->CreateTexture2D(&td, &init1, b.GetAddressOf())));
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ShaderView first, alias, distinct;
        assert(SUCCEEDED(device->CreateShaderResourceView(a.Get(), &sd, first.GetAddressOf())));
        assert(SUCCEEDED(device->CreateShaderResourceView(b.Get(), &sd, distinct.GetAddressOf())));
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        assert(SUCCEEDED(device->CreateShaderResourceView(a.Get(), &sd, alias.GetAddressOf())));
        assert(RefreshExistingTexture(context.Get(), first.Get(), first.Get()));
        assert(RefreshExistingTexture(context.Get(), first.Get(), alias.Get()));
        UINT n = 0;
        assert(first->GetPrivateData(liveCopyTag, &n, nullptr) == DXGI_ERROR_NOT_FOUND);
        assert(RefreshExistingTexture(context.Get(), first.Get(), distinct.Get()));
        auto readDesc = td;
        readDesc.Usage = D3D11_USAGE_STAGING;
        readDesc.BindFlags = 0;
        readDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        assert(SUCCEEDED(device->CreateTexture2D(&readDesc, nullptr, staging.GetAddressOf())));
        context->CopyResource(staging.Get(), a.Get());
        D3D11_MAPPED_SUBRESOURCE read{};
        assert(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &read)));
        assert(*static_cast<const std::uint32_t*>(read.pData) == pixels[1]);
        context->Unmap(staging.Get(), 0);
        std::puts("PASS: same-view and alias-view updates are no-ops; distinct compatible texture contents still copy.");
    }
    assert(argc == 2);
    const auto suffix = std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64());
    const auto tex = std::string("textures/NativePbrQA/room-") + suffix + ".dds";
    const auto local = std::filesystem::path("Data") / tex;
    std::filesystem::create_directories(local.parent_path());
    std::filesystem::copy_file(argv[1], local);
    auto waitFor = [&](bool expected) {
        const auto start = GetTickCount64();
        while (GetTickCount64() - start < 4000) {
            if (static_cast<bool>(ResolveRoomMap(device.Get(), 0, tex)) == expected) return true;
            Sleep(25);
        }
        return false;
    };
    assert(waitFor(true));
    std::filesystem::rename(local, local.string() + ".offline");
    if (!waitFor(false)) {
        std::puts("FAIL: removed loose cubemap still bound");
        return 1;
    }
    std::filesystem::rename(local.string() + ".offline", local);
    assert(waitFor(true));
    UINT cachedMip = 0;
    const auto hot = ResolveRoomMap(device.Get(), 0, tex, &cachedMip);
    assert(hot && cachedMip > 0 && cachedMip == ViewDescription(hot.Get()).TextureCube.MipLevels - 1u);
    std::puts("PASS: a loose HDR cube loads, disappears into fallback, and reloads; cached mip count matches the view.");
    const std::string missing = "textures/NativePbrQA/missing.dds";
    for (const auto& path : {missing, tex}) {
        const bool valid = path == tex;
        if (valid) {
            const auto start = GetTickCount64();
            while (!ReloadTexture(device.Get(), path, DXGI_FORMAT_UNKNOWN, TextureColorSpace::linear, true, true)) {
                assert(GetTickCount64() - start < 4000);
                Sleep(25);
            }
        }
        for (unsigned pass = 0; pass < 8; ++pass) {
            const auto start = std::chrono::steady_clock::now();
            for (unsigned i = 0; i < 100000; ++i) {
                if (pass % 2) {
                    auto v = ResolveRoomMap(device.Get(), i % 4, path);
                    assert(static_cast<bool>(v) == valid);
                } else {
                    auto v = ReloadTexture(device.Get(), path, DXGI_FORMAT_UNKNOWN, TextureColorSpace::linear, true, true);
                    const auto desc = ViewDescription(v.Get());
                    assert((desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE &&
                        IsHdrEnvironment(desc.Format) && desc.TextureCube.MipLevels >= 2) == valid);
                }
            }
            const auto ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now()-start).count();
            std::printf("%s %s CPU ns/lookup: %.2f\n", pass % 2 ? "cached" : "uncached", valid ? "valid" : "missing", ns / 100000.);
        }
    }
}
