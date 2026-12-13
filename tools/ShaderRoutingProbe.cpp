// Offline test of the creation hook with a real D3D11 WARP device.
#include "../src/Plugin.cpp"

#include <cassert>
#include <fstream>
#include <iterator>

namespace
{
    PixelShaderFactory underlyingCreate;
    ShaderId receivedId;

    HRESULT STDMETHODCALLTYPE RecordCreate(ID3D11Device* device, const void* code, SIZE_T size,
        ID3D11ClassLinkage* linkage, ID3D11PixelShader** output)
    {
        assert(ValidDxbc(code, size));
        std::memcpy(receivedId.data(), static_cast<const unsigned char*>(code) + 4, receivedId.size());
        return underlyingCreate(device, code, size, linkage, output);
    }

    std::vector<unsigned char> ReadBytecode(const wchar_t* path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }
}

int wmain(int count, wchar_t** paths)
{
    if (count != 3) return 2;
    const auto original = ReadBytecode(paths[1]);
    const auto replacement = ReadBytecode(paths[2]);
    assert(ValidDxbc(original.data(), original.size()) && ValidDxbc(replacement.data(), replacement.size()));
    ShaderId originalId, replacementId;
    std::copy_n(original.begin() + 4, originalId.size(), originalId.begin());
    std::copy_n(replacement.begin() + 4, replacementId.size(), replacementId.begin());
    assert(originalId != replacementId);

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    assert(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, &device, nullptr, nullptr)));
    auto** table = *reinterpret_cast<void***>(device.Get());
    underlyingCreate = reinterpret_cast<PixelShaderFactory>(table[pixelShaderSlot]);
    deviceHooks.push_back({table, RecordCreate});
    replacements.push_back({originalId, replacement, replacement, replacement});
    constexpr std::uint32_t technique = 0x01000001;
    techniques.emplace(technique, &replacements.front());

    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    deferEnbReplacement.store(true);
    assert(SUCCEEDED(CreatePixelShader(device.Get(), original.data(), original.size(), nullptr, &shader)));
    assert(receivedId == originalId && NativePbr::CanReplaceTechnique(technique, shader.Get()));
    assert(!NativePbr::CanReplaceTechnique(0x01000201, shader.Get()));
    Microsoft::WRL::ComPtr<ID3D11PixelShader> untracked;
    assert(SUCCEEDED(underlyingCreate(device.Get(), replacement.data(), replacement.size(), nullptr, &untracked)));
    assert(!NativePbr::CanReplaceTechnique(technique, untracked.Get()));

    const auto basicVariant = NativePbr::ShaderVariant::basic;
    const auto dryVariant = NativePbr::ShaderVariant::dry;
    auto* basic = NativePbr::ShaderForTechnique(device.Get(), technique, basicVariant);
    assert(basic && NativePbr::OriginalShaderIdMatches(basic, originalId.data()));
    assert(NativePbr::ShaderForTechnique(device.Get(), technique, basicVariant) == basic);
    auto* dry = NativePbr::ShaderForTechnique(device.Get(), technique, dryVariant);
    assert(dry && dry != basic && NativePbr::ShaderForTechnique(device.Get(), technique, dryVariant) == dry);

    deferEnbReplacement.store(false);
    shader.Reset();
    assert(SUCCEEDED(CreatePixelShader(device.Get(), original.data(), original.size(), nullptr, &shader)));
    assert(receivedId == replacementId && NativePbr::OriginalShaderIdMatches(shader.Get(), originalId.data()));
    std::puts("ENB routing preserved original bytecode, rejected unknown shaders, and reused the basic shader.");
}
