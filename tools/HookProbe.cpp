#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>

#include <cstdio>
#include <cstdint>

struct SkseInterface
{
    std::uint32_t skseVersion;
    std::uint32_t runtimeVersion;
    std::uint32_t editorVersion;
    std::uint32_t isEditor;
};

struct PluginInfo
{
    std::uint32_t infoVersion;
    const char* name;
    std::uint32_t version;
};

int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) {
        return 1;
    }
    const HMODULE plugin = LoadLibraryW(argv[1]);
    if (!plugin) {
        std::printf("LoadLibraryW failed: %lu\n", GetLastError());
        return 2;
    }
    const auto query = reinterpret_cast<bool(*)(const SkseInterface*, PluginInfo*)>(
        GetProcAddress(plugin, "SKSEPlugin_Query"));
    const auto load = reinterpret_cast<bool(*)(const SkseInterface*)>(
        GetProcAddress(plugin, "SKSEPlugin_Load"));
    PluginInfo info{};
    const SkseInterface target{ 0, 0x01050610, 0, 0 };
    const SkseInterface other{ 0, 0x01064920, 0, 0 };
    if (!query || !load || !query(&target, &info) || query(&other, &info) || !load(&target)) {
        return 3;
    }

    FILE* shaderFile = nullptr;
    if (_wfopen_s(&shaderFile, argv[2], L"rb") != 0) {
        return 4;
    }
    unsigned char bytes[65536];
    const auto size = std::fread(bytes, 1, sizeof(bytes), shaderFile);
    std::fclose(shaderFile);
    if (size == 0 || size == sizeof(bytes)) {
        return 5;
    }

    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    const HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
        0, nullptr, 0, D3D11_SDK_VERSION, nullptr, nullptr, &device, nullptr, &context);
    if (FAILED(result) || !device) {
        std::printf("D3D11CreateDeviceAndSwapChain: 0x%08lx\n", static_cast<unsigned long>(result));
        return 6;
    }
    ID3D11PixelShader* shader = nullptr;
    const HRESULT created = device->CreatePixelShader(bytes, size, nullptr, &shader);
    if (shader) shader->Release();
    if (context) context->Release();
    device->Release();
    std::printf("CreatePixelShader: 0x%08lx\n", static_cast<unsigned long>(created));
    return FAILED(created) ? 7 : 0;
}
