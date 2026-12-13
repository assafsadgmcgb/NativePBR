#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace
{
    struct Message
    {
        const char* sender;
        std::uint32_t type, dataLength;
        void* data;
    };
    using Listener = void (*)(Message*);
    struct Messaging
    {
        std::uint32_t version;
        bool (*registerListener)(std::uint32_t, const char*, Listener);
    };
    struct Interface
    {
        std::uint32_t version, runtime, editorVersion, isEditor;
        void* (*queryInterface)(std::uint32_t);
        std::uint32_t (*handle)();
    };
    struct Info
    {
        std::uint32_t version;
        const char* name;
        std::uint32_t pluginVersion;
    };

    Listener listener;
    bool reject;
    bool Register(std::uint32_t handle, const char* sender, Listener callback)
    {
        if (reject || handle != 7 || !sender || std::strcmp(sender, "SKSE") != 0 || !callback) return false;
        listener = callback;
        return true;
    }
    Messaging messaging{1, Register};
    void* QueryInterface(std::uint32_t id) { return id == 5 ? &messaging : nullptr; }
    std::uint32_t Handle() { return 7; }

    std::string ReadLog(const wchar_t* path)
    {
        const std::ifstream file(std::filesystem::path(path), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file.rdbuf()), {});
    }

    int Count(std::string_view text, std::string_view key)
    {
        int count = 0;
        for (auto pos = text.find(key); pos != text.npos; pos = text.find(key, pos + key.size())) ++count;
        return count;
    }

    bool Check(bool condition, const char* error)
    {
        if (!condition) std::fprintf(stderr, "FAIL: %s\n", error);
        return condition;
    }
}

// Run each case in a fresh non-game process. For the layout case, the isolated working
// directory must contain an actual compiled replacement at Data/SKSE/Plugins/NativePBR.
int wmain(int argc, wchar_t** argv)
{
    if (argc != 4 || std::filesystem::exists(argv[3])) {
        std::fprintf(stderr, "Usage: StartupGuardProbe DLL {no-messaging|rejected|missing-shaders|layout} NEW_LOG\n");
        return 1;
    }
    const std::wstring_view test(argv[2]);
    const bool noMessaging = test == L"no-messaging";
    reject = test == L"rejected";
    const bool missingShaders = test == L"missing-shaders";
    if (!noMessaging && !reject && !missingShaders && test != L"layout") return 1;
    if (!SetEnvironmentVariableW(L"NATIVEPBR_LOG", argv[3])) return 2;

    const auto dll = LoadLibraryW(argv[1]);
    if (!Check(dll != nullptr, "candidate DLL not loaded")) return 2;
    const auto query = reinterpret_cast<bool(*)(const Interface*, Info*)>(GetProcAddress(dll, "SKSEPlugin_Query"));
    const auto load = reinterpret_cast<bool(*)(const Interface*)>(GetProcAddress(dll, "SKSEPlugin_Load"));
    if (!Check(query && load, "missing SKSE exports")) return 2;
    const Interface target{0x02001400, 0x01050610, 0, 0, noMessaging ? nullptr : QueryInterface, Handle};
    auto unsupported = target;
    unsupported.runtime = 0x01064920;
    auto editor = target;
    editor.isEditor = 1;
    Info info{};
    if (!Check(!query(nullptr, &info) && !query(&target, nullptr) && !load(nullptr) &&
        !query(&unsupported, &info) && !load(&unsupported) && !query(&editor, &info) && !load(&editor) &&
        query(&target, &info) && info.version == 1 && info.pluginVersion == 54 && std::strcmp(info.name, "NativePBR") == 0,
        "runtime/editor gate or advertised version incorrect")) return 3;
    if (!Check(!std::filesystem::exists(argv[3]), "rejected load ran initialization")) return 3;
    if (!Check(load(&target), "valid SE load rejected")) return 4;
    constexpr std::string_view start = "installing hooks after SKSE plugin initialization";
    constexpr std::string_view skip = "hooks and lighting menu stay disabled";
    constexpr std::string_view menuBlocked = "lighting menu not registered";
    auto log = ReadLog(argv[3]);
    if (!Check(Count(log, "NativePBR 0.54-dev: SKSE plugin loaded") == 1 && Count(log, start) == 0 &&
        Count(log, skip) == ((noMessaging || reject) ? 1 : 0), "unexpected load-time hook activity or log")) return 4;

    if (noMessaging || reject) {
        if (!Check(!listener && Count(log, "attached to the Skyrim device import") == 0 &&
            Count(log, "registered Lighting menu") == 0, "inactive startup was not inert")) return 5;
    } else {
        if (!Check(listener != nullptr, "missing listener")) return 5;
        Message pre{"SKSE", 0, 0, nullptr}, other{"Other", 1, 0, nullptr}, absent{nullptr, 1, 0, nullptr};
        listener(nullptr); listener(&pre); listener(&other); listener(&absent);
        if (!Check(Count(ReadLog(argv[3]), start) == 0, "unrelated message began startup")) return 5;
        Message ready{"SKSE", 1, 0, nullptr};
        listener(&ready); listener(&ready);
        log = ReadLog(argv[3]);
        const char* failure = missingShaders ? "no compiled replacement shaders found" :
            "material hooks skipped because the EXE layout does not match 1.5.97";
        if (!Check(Count(log, start) == 1 && Count(log, failure) == 1 && Count(log, menuBlocked) == 1 &&
            Count(log, "attached to the Skyrim device import") == 0 && Count(log, "registered Lighting menu") == 0 &&
            Count(log, "D3D11 import was not restored") == 0,
            "expected fail-closed initialization exactly once")) return 6;
    }

    ID3D11Device* device = nullptr;
    const HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
        D3D11_SDK_VERSION, nullptr, nullptr, &device, nullptr, nullptr);
    if (!Check(SUCCEEDED(result) && device, "vanilla D3D11 WARP factory no longer works")) return 7;
    device->Release();
    if (!Check(Count(ReadLog(argv[3]), "attached to D3D11 pixel shader creation") == 0,
        "inactive startup observed the host device")) return 7;
    std::printf("Startup guard passed: %ls\n", argv[2]);
    return 0;
}
