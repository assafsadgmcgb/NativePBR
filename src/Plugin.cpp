#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "LightingSettings.h"
#include "LightInteropPreflight.h"
#include "MaterialRoute57.h"
#include <intrin.h>
#include "DynamicProbe.h"
#include "MaterialBinding.h"
#include "LampAuto90.h"
#include "NifMaterialReload.h"
#include "TextureReload.h"

namespace
{
    constexpr std::uint32_t supportedRuntime = 0x01050610;  // Skyrim SE 1.5.97
    constexpr std::uint32_t messagingInterfaceId = 5;
    constexpr std::uint32_t postPostLoadMessage = 1;
    constexpr std::size_t pixelShaderSlot = 15;
    constexpr std::size_t maxReplacementSize = 1024 * 1024;

    // Prefix of the SDK's legacy interfaces used by the 1.5.97 loader.
    struct SkseInterface
    {
        std::uint32_t skseVersion;
        std::uint32_t runtimeVersion;
        std::uint32_t editorVersion;
        std::uint32_t isEditor;
        void* (*queryInterface)(std::uint32_t);
        std::uint32_t (*getPluginHandle)();
    };

    struct SkseMessage
    {
        const char* sender;
        std::uint32_t type;
        std::uint32_t dataLength;
        void* data;
    };

    struct SkseMessagingInterface
    {
        std::uint32_t version;
        bool (*registerListener)(std::uint32_t, const char*, void (*)(SkseMessage*));
    };

    struct PluginInfo
    {
        std::uint32_t infoVersion;
        const char* name;
        std::uint32_t version;
    };

    using DeviceFactory = decltype(&D3D11CreateDeviceAndSwapChain);
    using PixelShaderFactory = HRESULT(STDMETHODCALLTYPE*)(
        ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**);

    using ShaderId = std::array<unsigned char, 16>;

    struct PackShaderIds
    {
        ShaderId original;
        std::uint32_t technique;
        ShaderId advanced, basic, dry;
    };
#include "ShaderPackData.h"

    struct Replacement
    {
        ShaderId originalId{};
        std::vector<unsigned char> bytecode, basicBytecode, dryBytecode;
        std::uint32_t technique{};
    };

    struct DeviceHook
    {
        void** table;
        PixelShaderFactory create;
    };

    std::vector<Replacement> replacements;
    std::unordered_map<std::uint32_t, const Replacement*> techniques;
    std::vector<DeviceHook> deviceHooks;
    std::atomic<DeviceFactory> originalDeviceFactory{ nullptr };
    std::atomic_bool materialHooksReady;
    std::atomic_bool deferEnbReplacement;
    std::atomic<HMODULE> routeLamp{};
    constexpr GUID materialRoute57Tag{0xf3e15ab8,0x778f,0x484b,{0xa8,0x27,0x35,0xb6,0x06,0xcc,0xcd,0xc2}};

    // Index by immutable replacement order. A provider object can serve several vanilla techniques.
#include "LampResourceCheck64.inl"
    struct LampContract { std::uint32_t technique; ShaderId shader; };
    constexpr LampContract lampContracts[] = {
#include "LampContracts64.inl"
    };
    using NativePbr::ScreenContract80;
    using NativePbr::screenContracts80;
    using NativePbr::screenFlag80;
    constexpr GUID lampLightsTag{0x1f37f1dc,0xffca,0x491e,{0x9d,0x55,0x61,0xe3,0xbb,0x9f,0x34,0xc1}};
    using LampTechniqueMask = std::array<std::uint32_t, 3>;
    static_assert(std::size(shaderPack) <= 96);
    std::atomic<HMODULE> lamp131{};
    constexpr GUID lamp131Tag{0xdd5b0a16,0x43c6,0x474e,{0x8a,0x3c,0xfb,0x2b,0x3e,0x18,0x0d,0x1e}};

    SRWLOCK deviceLock = SRWLOCK_INIT;
    std::wstring logPath;

    void InitializeLog()
    {
        wchar_t path[32768];
        auto length = GetEnvironmentVariableW(L"NATIVEPBR_LOG", path, ARRAYSIZE(path));
        if (length && length < ARRAYSIZE(path)) {
            logPath.assign(path, length);
            return;
        }
        length = GetTempPathW(ARRAYSIZE(path), path);
        if (length && length < ARRAYSIZE(path)) {
            logPath.assign(path, length);
            logPath += L"NativePBR.log";
            const auto file = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        }
    }

    void Log(const char* message)
    {
        OutputDebugStringA(message);
        if (logPath.empty()) return;
        const HANDLE file = CreateFileW(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            DWORD written;
            WriteFile(file, message, static_cast<DWORD>(std::strlen(message)), &written, nullptr);
            CloseHandle(file);
        }
    }

    bool DetectEnbFactory(const void* address)
    {
        HMODULE module = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(address), &module)) {
            char path[32768];
            const DWORD length = GetModuleFileNameA(module, path, ARRAYSIZE(path));
            if (length && length < ARRAYSIZE(path)) {
                const std::string message = std::string("NativePBR: D3D11 factory in ") + path + '\n';
                Log(message.c_str());
            }
        }
        const auto enbExports = [](HMODULE candidate) {
            return candidate && GetProcAddress(candidate, "ENBGetSDKVersion") &&
                GetProcAddress(candidate, "ENBGetRenderInfo");
        };
        return enbExports(module) || enbExports(GetModuleHandleW(L"d3d11.dll"));
    }

    bool ValidDxbc(const void* bytes, std::size_t size)
    {
        if (!bytes || size < 32 || std::memcmp(bytes, "DXBC", 4) != 0) {
            return false;
        }
        std::uint32_t containerSize;
        std::memcpy(&containerSize, static_cast<const unsigned char*>(bytes) + 24, sizeof(containerSize));
        return size == containerSize;
    }

    const PackShaderIds* PackEntry(const ShaderId& original)
    {
        const auto end = std::end(shaderPack);
        const auto found = std::lower_bound(std::begin(shaderPack), end, original,
            [](const PackShaderIds& entry, const ShaderId& key) { return entry.original < key; });
        return found != end && found->original == original ? found : nullptr;
    }

    unsigned char HexDigit(wchar_t digit)
    {
        if (digit >= L'0' && digit <= L'9') return static_cast<unsigned char>(digit - L'0');
        if (digit >= L'A' && digit <= L'F') return static_cast<unsigned char>(digit - L'A' + 10);
        return static_cast<unsigned char>(digit - L'a' + 10);
    }

    void ReadReplacements()
    {
        // MO2 exposes loose files beneath the standard virtual Data directory.
        const std::wstring directory = L"Data\\SKSE\\Plugins\\NativePBR\\";
        WIN32_FIND_DATAW entry{};
        HANDLE search = FindFirstFileW((directory + L"*.cso").c_str(), &entry);
        if (search == INVALID_HANDLE_VALUE) {
            return;
        }
        do {
            const std::wstring filename(entry.cFileName);
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || filename.size() != 36 ||
                filename.find_first_not_of(L"0123456789abcdefABCDEF", 0) != 32 ||
                lstrcmpiW(filename.c_str() + 32, L".cso") != 0 || entry.nFileSizeHigh ||
                entry.nFileSizeLow > maxReplacementSize) {
                continue;
            }

            Replacement replacement;
            replacement.bytecode.resize(entry.nFileSizeLow);
            const HANDLE file = CreateFileW((directory + filename).c_str(), GENERIC_READ,
                FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) {
                continue;
            }
            DWORD read = 0;
            const BOOL ok = ReadFile(file, replacement.bytecode.data(), entry.nFileSizeLow, &read, nullptr);
            CloseHandle(file);
            if (!ok || read != entry.nFileSizeLow || !ValidDxbc(replacement.bytecode.data(), read)) {
                continue;
            }
            for (std::size_t i = 0; i < replacement.originalId.size(); ++i) {
                replacement.originalId[i] = static_cast<unsigned char>(
                    (HexDigit(filename[2 * i]) << 4) | HexDigit(filename[2 * i + 1]));
            }
            const auto* pack = PackEntry(replacement.originalId);
            if (!pack || !std::equal(pack->advanced.begin(), pack->advanced.end(), replacement.bytecode.begin() + 4)) {
                Log("NativePBR: ignored pixel shader from a different build.\n");
                continue;
            }
            const auto loadVariant = [&](const wchar_t* folder, const ShaderId& expected, std::vector<unsigned char>& bytecode) {
                const HANDLE variantFile = CreateFileW((directory + folder + filename).c_str(), GENERIC_READ,
                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (variantFile == INVALID_HANDLE_VALUE) return;
                const DWORD size = GetFileSize(variantFile, nullptr);
                if (size && size <= maxReplacementSize) {
                    bytecode.resize(size);
                    DWORD bytesRead = 0;
                    if (!ReadFile(variantFile, bytecode.data(), size, &bytesRead, nullptr) || bytesRead != size ||
                        !ValidDxbc(bytecode.data(), size)) bytecode.clear();
                }
                CloseHandle(variantFile);
                if (!bytecode.empty() && (!std::equal(expected.begin(), expected.end(), bytecode.begin() + 4) ||
                    !NativePbr::MaterialRoute57::MatchingIo(replacement.bytecode, bytecode))) {
                    bytecode.clear();
                    Log("NativePBR: ignored mismatched optional pixel shader variant.\n");
                }
            };
            loadVariant(L"Basic\\", pack->basic, replacement.basicBytecode);
            loadVariant(L"Dry\\", pack->dry, replacement.dryBytecode);
            replacements.push_back(std::move(replacement));
        } while (FindNextFileW(search, &entry));
        FindClose(search);
        std::sort(replacements.begin(), replacements.end(),
            [](const Replacement& left, const Replacement& right) { return left.originalId < right.originalId; });

        std::ifstream manifest(std::filesystem::path(directory + L"techniques.txt"));
        std::string line, techniqueText, hex, extra;
        while (std::getline(manifest, line)) {
            if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
            line.resize(std::min(line.size(), line.find_first_of("#;")));
            std::istringstream row(line);
            if (!(row >> techniqueText >> hex) || (row >> extra) || techniqueText.size() != 8 ||
                hex.size() != 32 || hex.find_first_not_of("0123456789abcdefABCDEF") != hex.npos) continue;
            std::uint32_t technique{};
            const auto end = techniqueText.data() + techniqueText.size();
            const auto parsed = std::from_chars(techniqueText.data(), end, technique, 16);
            if (parsed.ec != std::errc{} || parsed.ptr != end || technique >> 24 != 1) continue;
            ShaderId id{};
            for (std::size_t i = 0; i < id.size(); ++i) {
                id[i] = static_cast<unsigned char>((HexDigit(hex[2 * i]) << 4) | HexDigit(hex[2 * i + 1]));
            }
            const auto* pack = PackEntry(id);
            if (!pack || pack->technique != technique) continue;
            const auto match = std::lower_bound(replacements.begin(), replacements.end(), id,
                [](const Replacement& candidate, const ShaderId& key) { return candidate.originalId < key; });
            if (match != replacements.end() && match->originalId == id) { match->technique = technique; techniques.emplace(technique, &*match); }
        }

        if (techniques.empty()) Log("NativePBR: no valid shader technique mapping was loaded.\n");
    }

    bool PatchPointer(void** slot, void* expected, void* replacement)
    {
        DWORD oldProtection;
        if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &oldProtection)) {
            return false;
        }
        const auto previous = InterlockedCompareExchangePointer(
            reinterpret_cast<void* volatile*>(slot), replacement, expected);
        DWORD ignored;
        VirtualProtect(slot, sizeof(*slot), oldProtection, &ignored);
        return previous == expected;
    }

    void** FindImport(const char* module, const char* name)
    {
        auto* image = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        if (!image) {
            return nullptr;
        }
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) {
            return nullptr;
        }
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return nullptr;
        }
        const auto importDirectory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!importDirectory.VirtualAddress) {
            return nullptr;
        }
        const auto* imports = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(
            image + importDirectory.VirtualAddress);
        const auto count = importDirectory.Size / sizeof(*imports);
        for (std::size_t i = 0; i < count && imports[i].Name; ++i) {
            const auto& entry = imports[i];
            if (lstrcmpiA(reinterpret_cast<const char*>(image + entry.Name), module) != 0 ||
                !entry.OriginalFirstThunk || !entry.FirstThunk) {
                continue;
            }
            const auto* lookup = reinterpret_cast<const IMAGE_THUNK_DATA64*>(image + entry.OriginalFirstThunk);
            auto* slots = reinterpret_cast<void**>(image + entry.FirstThunk);
            for (std::size_t j = 0; lookup[j].u1.AddressOfData; ++j) {
                if (IMAGE_SNAP_BY_ORDINAL64(lookup[j].u1.Ordinal)) {
                    continue;
                }
                const auto* symbol = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(
                    image + lookup[j].u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<const char*>(symbol->Name), name) == 0) {
                    return &slots[j];
                }
            }
        }
        return nullptr;
    }

    HRESULT STDMETHODCALLTYPE CreatePixelShader(ID3D11Device* device, const void* bytes, SIZE_T length,
        ID3D11ClassLinkage* linkage, ID3D11PixelShader** output)
    {
        const auto caller = _ReturnAddress();
        auto** table = *reinterpret_cast<void***>(device);
        AcquireSRWLockShared(&deviceLock);
        const auto hook = std::find_if(deviceHooks.begin(), deviceHooks.end(),
            [table](const DeviceHook& entry) { return entry.table == table; });
        const auto create = hook == deviceHooks.end() ? nullptr : hook->create;
        ReleaseSRWLockShared(&deviceLock);
        if (!create || create == CreatePixelShader) return E_UNEXPECTED;
        // Detect a third-party forwarding chain that leads back to the same device.
        struct Call { ID3D11Device* device; Call* previous; };
        thread_local Call* current = nullptr;
        for (auto* call = current; call; call = call->previous)
            if (call->device == device) return E_UNEXPECTED;
        Call call{device, current};
        struct RestoreCall {
            Call*& current;
            Call* previous;
            ~RestoreCall() { current = previous; }
        } restore{current, current};
        current = &call;
        if (output && !linkage && ValidDxbc(bytes, length)) {
            ShaderId id;
            std::memcpy(id.data(), static_cast<const unsigned char*>(bytes) + 4, id.size());
            using namespace NativePbr::MaterialRoute57;
            const auto lamp = routeLamp.load(std::memory_order_relaxed);
            if (lamp && length == lampByteCount && id == lampId) {
                HMODULE sender{};
                const bool owner = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(caller), &sender)
                    && sender == lamp;
                const auto technique = techniques.find(onlyTechnique);
                const auto deferred = deferEnbReplacement.load(std::memory_order_relaxed);
                const Bytes original{static_cast<const unsigned char*>(bytes), length};
                bool signatures = false;
                if (owner && !linkage && deferred && technique != techniques.end() &&
                    technique->second->originalId == originalId) {
                    const auto& r = *technique->second;
                    signatures = SameIo(original, r.bytecode) && SameIo(original, r.basicBytecode) &&
                        SameIo(original, r.dryBytecode);
                }
                const bool eligible = Approve({true, deferred, true, owner, !linkage, signatures});
                // Preserve the original creation; routing is per named draw, never global.
                const HRESULT result = create(device, bytes, length, linkage, output);
                if (SUCCEEDED(result) && *output) {
                    NativePbr::TagOriginalShaderId(*output, id.data());
                    const BYTE stamp = 1;
                    if (eligible && SUCCEEDED((*output)->SetPrivateData(materialRoute57Tag, sizeof(stamp), &stamp))) {
                        NativePbr::SetLamplighterRouteStatus(NativePbr::RouteStatus::validated);
                        if (HasLamp131Resources(original)) {
                            const UINT tech = onlyTechnique;
                            (*output)->SetPrivateData(lampLightsTag, sizeof(tech), &tech);
                        }
                        Log("NativePBR Route57: approved scoped 1.2.0 candidate; original shader creation preserved.\n");
                    } else {
                        Log("NativePBR Route57: known shader refused by caller, linkage, signature, or ENB gate.\n");
                    }
                }
                return result;
            }

            const auto replacement = std::lower_bound(replacements.begin(), replacements.end(), id,
                [](const Replacement& entry, const ShaderId& key) { return entry.originalId < key; });
            const bool known = replacement != replacements.end() && replacement->originalId == id;
            if (known && !linkage && MatchingIo(Bytes{static_cast<const unsigned char*>(bytes), length}, replacement->bytecode)) {
                if (!deferEnbReplacement.load(std::memory_order_relaxed)) {
                    ID3D11PixelShader* shader = nullptr;
                    const HRESULT result = create(device, replacement->bytecode.data(), replacement->bytecode.size(),
                        linkage, &shader);
                    if (SUCCEEDED(result) && shader) {
                        NativePbr::TagReplacementShader(shader);
                        NativePbr::TagOriginalShaderId(shader, id.data());
                        *output = shader;
                        return result;
                    }
                    if (shader) shader->Release();
                    Log("NativePBR: replacement failed; using the game's pixel shader.\n");
                }
                const HRESULT result = create(device, bytes, length, linkage, output);
                if (SUCCEEDED(result) && *output) NativePbr::TagOriginalShaderId(*output, id.data());
                return result;
            }
            const auto modernLamp = lamp131.load(std::memory_order_relaxed);
            const auto provider = modernLamp ? modernLamp : lamp;
            if (!known && provider && deferEnbReplacement.load(std::memory_order_relaxed)) {
                HMODULE sender{};
                if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCWSTR>(caller), &sender) && sender == provider) {
                    const Bytes source{static_cast<const unsigned char*>(bytes), length};
                    LampTechniqueMask mask{};
                    const auto contract = std::find_if(std::begin(lampContracts),std::end(lampContracts),
                        [&](const LampContract& entry){ return entry.shader == id; });
                    const auto screen=std::find_if(std::begin(screenContracts80),std::end(screenContracts80),
                        [&](const ScreenContract80& s){return s.shader==id && s.size==length;});
                    const bool cachedScreen=screen!=std::end(screenContracts80);
                    const bool screenOnly=modernLamp && HasLamp131Resources(source,true);
                    const bool fixedFull=modernLamp && contract!=std::end(lampContracts);
                    // A recognized cache entry must not fall through to generic IO matching.
                    if (fixedFull && (screenOnly || !HasLamp131Resources(source)))
                        return create(device,bytes,length,linkage,output);
                    if (cachedScreen && !screenOnly) return create(device,bytes,length,linkage,output);
                    const auto compatible = [&](Bytes target) {
                        return SameSignature(source, target, true, true, false) &&
                            SameSignature(source, target, false, true, false);
                    };
                    for (size_t i = 0; i < replacements.size() && i < mask.size()*32; ++i) {
                        const auto& r = replacements[i];
                        const auto fixed = fixedFull ? contract->technique : cachedScreen ? screen->technique : 0u;
                        if (fixed) {
                            const auto exact = techniques.find(fixed);
                            if (exact == techniques.end() || exact->second != &r) continue;
                        } else if (screenOnly && !NativePbr::IsScreenTechnique90(r.technique)) continue;
                        const bool certified = fixedFull && MatchingIo(source,r.bytecode) &&
                            MatchingIo(source,r.basicBytecode) && MatchingIo(source,r.dryBytecode);
                        if (certified || (!fixedFull && compatible(r.bytecode) && compatible(r.basicBytecode) && compatible(r.dryBytecode)))
                            mask[i/32] |= 1u << (i%32);
                    }
                    const HRESULT result = create(device, bytes, length, linkage, output);
                    if (SUCCEEDED(result) && *output) {
                        NativePbr::TagOriginalShaderId(*output, id.data());
                        if (mask[0] || mask[1] || mask[2]) {
                            const bool knownLayout = modernLamp && contract != std::end(lampContracts);
                            // Some 1.2.0 variants share the full layout. Require the actual declarations and index pattern.
                            if (screenOnly || knownLayout || HasLamp131Resources(source)) {
                                const UINT certified = screenOnly ? ((cachedScreen ? screen->technique : 0u) | screenFlag80) :
                                    knownLayout ? contract->technique : 0u;
                                (*output)->SetPrivateData(lampLightsTag,sizeof(certified),&certified);
                            }
                        }
                        if ((mask[0] || mask[1] || mask[2]) &&
                            SUCCEEDED((*output)->SetPrivateData(lamp131Tag, sizeof(mask), mask.data())))
                            NativePbr::SetLamplighterRouteStatus(NativePbr::RouteStatus::validated);
                    }
                    return result;
                }
            }
            if (!known && NativePbr::MaterialTraceEnabled()) {
                const HRESULT result = create(device, bytes, length, linkage, output);
                if (SUCCEEDED(result) && *output) NativePbr::TagOriginalShaderId(*output, id.data());
                return result;
            }
        }
        return create(device, bytes, length, linkage, output);
    }

    void ObserveDevice(ID3D11Device* device)
    {
        auto** table = *reinterpret_cast<void***>(device);
        AcquireSRWLockExclusive(&deviceLock);
        const auto hook = std::find_if(deviceHooks.begin(), deviceHooks.end(),
            [table](const DeviceHook& entry) { return entry.table == table; });
        if (hook == deviceHooks.end()) {
            void** slot = &table[pixelShaderSlot];
            const auto previous = *slot;
            if (previous == reinterpret_cast<void*>(&CreatePixelShader)) {
                // A copied vtable no longer identifies the original by its address.
                const auto known = deviceHooks.empty() ? nullptr : deviceHooks.front().create;
                if (known && std::all_of(deviceHooks.begin(), deviceHooks.end(),
                    [known](const DeviceHook& entry) { return entry.create == known; })) {
                    deviceHooks.push_back({table, known});
                } else {
                    Log("NativePBR: copied D3D11 table has no unambiguous downstream factory.\n");
                }
                ReleaseSRWLockExclusive(&deviceLock);
                return;
            }
            if (!previous) {
                ReleaseSRWLockExclusive(&deviceLock);
                return;
            }
            deviceHooks.push_back({table, reinterpret_cast<PixelShaderFactory>(previous)});
            if (!PatchPointer(slot, previous, reinterpret_cast<void*>(&CreatePixelShader))) {
                deviceHooks.pop_back();
                Log("NativePBR: could not attach to pixel shader creation.\n");
            } else {
                Log("NativePBR: attached to D3D11 pixel shader creation.\n");
            }
        }
        ReleaseSRWLockExclusive(&deviceLock);
    }

    HRESULT WINAPI CreateDeviceAndSwapChain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE type, HMODULE software,
        UINT flags, const D3D_FEATURE_LEVEL* levels, UINT levelCount, UINT sdk,
        const DXGI_SWAP_CHAIN_DESC* description, IDXGISwapChain** chain, ID3D11Device** device,
        D3D_FEATURE_LEVEL* selectedLevel, ID3D11DeviceContext** context)
    {
        const HRESULT result = originalDeviceFactory.load()(adapter, type, software, flags,
            levels, levelCount, sdk, description, chain, device, selectedLevel, context);
        if (SUCCEEDED(result) && device && *device && materialHooksReady.load()) {
            ObserveDevice(*device);
        }
        return result;
    }

    template<class Char> using OpenFile = HANDLE (WINAPI*)(const Char*, DWORD, DWORD,
        LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
    template<class Char> std::atomic<OpenFile<Char>> openFile;

    template<class Char>
    HANDLE WINAPI OpenGameFile(const Char* path, DWORD access, DWORD sharing, LPSECURITY_ATTRIBUTES security,
        DWORD creation, DWORD flags, HANDLE templateFile)
    {
        HANDLE file = openFile<Char>.load()(path, access, sharing, security, creation, flags, templateFile);
        const DWORD lastError = GetLastError();
        if (file != INVALID_HANDLE_VALUE && path && creation == OPEN_EXISTING && (access & GENERIC_READ)) {
            std::basic_string_view<Char> name(path);
            if (name.size() > 4) {
                const auto ext = name.substr(name.size() - 4);
                if (ext[0] == '.' && (ext[1] | 32) == 'n' && (ext[2] | 32) == 'i' && (ext[3] | 32) == 'f')
                    NativePbr::ObserveOpenedNif(file);
            }
        }
        SetLastError(lastError);
        return file;
    }

    template<class Char> void ObserveFileOpens(const char* name)
    {
        auto slot = FindImport("kernel32.dll", name);
        if (!slot || !*slot) return;
        auto previous = *slot;
        openFile<Char>.store(reinterpret_cast<OpenFile<Char>>(previous));
        if (PatchPointer(slot, previous, reinterpret_cast<void*>(&OpenGameFile<Char>))) {
            Log(name);
            Log(" loose NIF discovery enabled.\n");
        }
    }

    bool InstallHooks()
    {
        ReadReplacements();
        if (replacements.empty() || techniques.empty()) {
            Log("NativePBR: shader pack incomplete; leaving the existing shaders active.\n");
            return false;
        }
        auto** slot = FindImport("d3d11.dll", "D3D11CreateDeviceAndSwapChain");
        if (!slot || !*slot) {
            Log("NativePBR: the game has no compatible D3D11 device import.\n");
            return false;
        }
        const auto previous = *slot;
        const bool enb = DetectEnbFactory(previous);
        const bool standaloneLamp = !enb && (lamp131.load(std::memory_order_relaxed) || routeLamp.load(std::memory_order_relaxed)) && NativePbr::LamplighterMaterialRouteEnabled();
        const bool defer = (enb && NativePbr::PreserveEnbShaders()) || standaloneLamp;
        deferEnbReplacement.store(defer, std::memory_order_relaxed);
        if (!defer && (routeLamp.load(std::memory_order_relaxed) || lamp131.load(std::memory_order_relaxed))) NativePbr::SetLamplighterRouteStatus(NativePbr::RouteStatus::needsEnb);
        if (standaloneLamp) Log("NativePBR: standalone Lamplighter deferred material routing.\n");
        else if (defer) Log("NativePBR: ENB exports detected; keeping initial shader bytecode and selecting PBR at draw time.\n");
        else if (enb) Log("NativePBR: ENB exports detected; PreserveEnbShaders=0 retains creation-time replacement.\n");
        originalDeviceFactory.store(reinterpret_cast<DeviceFactory>(previous));
        if (!PatchPointer(slot, previous, reinterpret_cast<void*>(&CreateDeviceAndSwapChain))) {
            originalDeviceFactory.store(nullptr);
            Log("NativePBR: D3D11 device import changed before installation.\n");
            return false;
        }
        if (!NativePbr::InstallMaterialHooks(Log, PatchPointer)) {
            if (!PatchPointer(slot, reinterpret_cast<void*>(&CreateDeviceAndSwapChain), previous)) {
                Log("NativePBR: D3D11 import was not restored; any remaining wrapper only forwards to the original factory.\n");
            }
            Log("NativePBR: material hooks unavailable; keeping the game's pixel shaders.\n");
            return false;
        }
        NativePbr::InitializeTextureReload(reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)));
        NativePbr::InitializeNifMaterialReload(NativePbr::MaintainTextureCache,
            GetEnvironmentVariableW(L"NATIVEPBR_CACHE_STATS",nullptr,0) ? Log : nullptr);
        NativePbr::ConfigureDynamicProbe(Log, PatchPointer);
        materialHooksReady.store(true);
        NativePbr::SetEnbStartupMode(enb, defer);
        ObserveFileOpens<char>("CreateFileA");
        ObserveFileOpens<wchar_t>("CreateFileW");
        Log("NativePBR: attached to the Skyrim device import.\n");
        return true;
    }


    void ReportLightingInterop()
    {
        using namespace NativePbr::LightingInterop;
        const auto lamp = GetModuleHandleW(L"Lamplighter.dll");
        if (!lamp) return;
        const bool terrain = GetModuleHandleW(L"TerrainHelper.dll") != nullptr;
        const bool cs = GetModuleHandleW(L"CommunityShaders.dll") != nullptr;
        Version v{};
        // Public SKSE version descriptor only. Never call a provider export or inspect private buffers.
        const auto entry = reinterpret_cast<const void*>(GetProcAddress(lamp, "SKSEPlugin_Version"));
        MEMORY_BASIC_INFORMATION region{};
        if (entry && VirtualQuery(entry, &region, sizeof(region)) == sizeof(region) &&
            region.AllocationBase == lamp && region.State == MEM_COMMIT && region.Type == MEM_IMAGE &&
            !(region.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && (region.Protect & 0xeeu)) {
            const auto address = reinterpret_cast<std::uintptr_t>(entry);
            const auto base = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
            const auto offset = address - base;
            std::uint32_t prefix[2]{};
            if (address >= base && offset <= region.RegionSize && region.RegionSize - offset >= sizeof(prefix)) {
                std::memcpy(prefix, entry, sizeof(prefix));
                v = Decode(prefix[0], prefix[1]);
            }
        }

        if (!cs && v.known && v.major == 1 && v.minor == 2 && v.patch == 0 && v.build == 0) {
            // Prepare stamps independent of the live switch. Off at startup must still allow On later.
            routeLamp.store(lamp, std::memory_order_relaxed);
            NativePbr::SetLamplighterRouteStatus(NativePbr::RouteStatus::waiting);
            Log("NativePBR Route58: exact Lamplighter 1.2.0 contract eligible; runtime menu decides named draws.\n");
        }

        if (!cs && !terrain && !GetModuleHandleW(L"intellightent-ng.dll") &&
            !GetModuleHandleW(L"NativeMeshLightFlickerFix.dll") && v.known &&
            v.major == 1 && v.minor == 3 && v.patch == 1 && v.build == 0) {
            lamp131.store(lamp, std::memory_order_relaxed);
            Log("NativePBR: Lamplighter 1.3.1 per-draw signature checks enabled.\n");
            NativePbr::SetLamplighterRouteStatus(NativePbr::RouteStatus::waiting);
        }
        if (!lamp131.load() && !routeLamp.load(std::memory_order_relaxed)) NativePbr::SetLamplighterRouteStatus(NativePbr::RouteStatus::unsupported);
        char text[200]{};
        if (v.known) {
            std::snprintf(text, sizeof(text),
                "NativePBR LightInterop: Lamplighter %u.%u.%u (build %u) module present; provider API not verified.\n",
                v.major, v.minor, v.patch, v.build);
            Log(text);
        } else {
            Log("NativePBR LightInterop: Lamplighter module present, version unknown; provider API not verified.\n");
        }
        switch (Classify(true, v, terrain, cs)) {
        case State::terrainHelperConflict:
            Log("NativePBR LightInterop: TerrainHelper is loaded; Lamplighter 1.3.0/1.3.1 documents self-disable on this combination. This is not a Lamplighter-active test.\n");
            break;
        case State::communityShadersConflict:
            Log("NativePBR LightInterop: CommunityShaders is loaded; Lamplighter documents this combination as unsupported.\n");
            break;
        default:
            Log("NativePBR LightInterop: external lighting enabled per draw only on verified 1.2.0/1.3.1 resource layouts.\n");
            break;
        }
    }

    void OnSkseMessage(SkseMessage* message)
    {
        if (!message || !message->sender || std::strcmp(message->sender, "SKSE") != 0) return;
        constexpr std::uint32_t preLoadGameMessage = 2, postLoadGameMessage = 3, newGameMessage = 7;
        if (message->type == preLoadGameMessage || message->type == postLoadGameMessage || message->type == newGameMessage) {
            NativePbr::RequestDynamicProbeHistoryReset();
            return;
        }
        if (message->type != postPostLoadMessage) return;
        static std::atomic_bool started;
        if (started.exchange(true)) return;
        Log("NativePBR: installing hooks after SKSE plugin initialization.\n");
        ReportLightingInterop();
        if (InstallHooks()) {
            NativePbr::RegisterLightingMenu(Log);
        } else {
            Log("NativePBR: startup checks failed; lighting menu not registered.\n");
        }
    }
}

bool NativePbr::HasReplacementTechnique(std::uint32_t technique)
{
    return techniques.contains(technique);
}

bool NativePbr::CanReplaceTechnique(std::uint32_t technique, ID3D11PixelShader* shader)
{
    const auto found = techniques.find(technique);
    return found != techniques.end() && OriginalShaderIdMatches(shader, found->second->originalId.data());
}


bool NativePbr::HasLampLightContract(ID3D11PixelShader* shader, std::uint32_t technique, bool* screenOnly)
{
    UINT length=sizeof(technique);
    std::uint32_t certified{};
    const bool valid=shader && SUCCEEDED(shader->GetPrivateData(lampLightsTag,&length,&certified)) &&
        length==sizeof(certified) && MatchesLamp90(certified,technique);
    if (screenOnly) *screenOnly=valid && (certified & screenFlag80)!=0;
    return valid;
}

bool NativePbr::CanRouteLampOverlay(std::uint32_t technique, ID3D11PixelShader* record, ID3D11PixelShader* bound)
{
    if (!bound || !record || (!lamp131.load(std::memory_order_relaxed) && !routeLamp.load(std::memory_order_relaxed)) ||
        !deferEnbReplacement.load(std::memory_order_relaxed) || !LamplighterMaterialRouteEnabled()) return false;
    const auto it = techniques.find(technique);
    if (it == techniques.end()) return false;
    // Either the engine record owns this stamped provider shader, or the underlying record is verified stock.
    if (bound != record && !OriginalShaderIdMatches(record, it->second->originalId.data())) return false;
    LampTechniqueMask mask{};
    UINT size = sizeof(mask);
    const auto index = static_cast<size_t>(it->second - replacements.data());
    return index < mask.size()*32 && SUCCEEDED(bound->GetPrivateData(lamp131Tag, &size, mask.data())) &&
        size == sizeof(mask) && (mask[index/32] & (1u << (index%32)));
}

bool NativePbr::CanRouteLamplighterMaterial(std::uint32_t technique, ID3D11PixelShader* shader)
{
    if (!shader || technique != MaterialRoute57::onlyTechnique || !routeLamp.load(std::memory_order_relaxed) ||
        !LamplighterMaterialRouteEnabled() || !deferEnbReplacement.load(std::memory_order_relaxed)) return false;
    UINT size = 1;
    BYTE stamp = 0;
    const bool stamped = SUCCEEDED(shader->GetPrivateData(materialRoute57Tag, &size, &stamp)) && size == 1 && stamp == 1;
    return MaterialRoute57::DrawAllowed(true, true, stamped, technique);
}

ID3D11PixelShader* NativePbr::ShaderForTechnique(ID3D11Device* device, std::uint32_t technique, ShaderVariant variant)
{
    const auto found = techniques.find(technique);
    if (found == techniques.end()) return nullptr;
    using Microsoft::WRL::ComPtr;
    thread_local ComPtr<ID3D11Device> cachedDevice;
    struct CachedShader {
        ComPtr<ID3D11PixelShader> shader;
        ULONGLONG retryAfter{};
    };
    thread_local std::unordered_map<std::uint32_t, CachedShader> shaders;
    if (cachedDevice.Get() != device) {
        shaders.clear();
        cachedDevice = device;
    }
    const auto& replacement = *found->second;
    const auto& bytecode = variant == ShaderVariant::basic ? replacement.basicBytecode :
        variant == ShaderVariant::dry ? replacement.dryBytecode : replacement.bytecode;
    if (bytecode.empty()) return nullptr;
    const auto key = technique | (static_cast<std::uint32_t>(variant) << 30);
    auto& entry = shaders.try_emplace(key).first->second;
    if (!entry.shader) {
        const auto now = GetTickCount64();
        if (now < entry.retryAfter) return nullptr;
        ComPtr<ID3D11PixelShader> shader;
        if (SUCCEEDED(device->CreatePixelShader(bytecode.data(), bytecode.size(),
                nullptr, &shader)) && shader) {
            TagReplacementShader(shader.Get());
            TagOriginalShaderId(shader.Get(), replacement.originalId.data());
            entry.shader = std::move(shader);
            char message[128]{};
            const char* name = variant == ShaderVariant::basic ? "basic" :
                variant == ShaderVariant::dry ? "advanced without water film" : "advanced";
            std::snprintf(message, sizeof(message), "NativePBR: prepared %s draw-time shader for technique %08x.\n", name, technique);
            Log(message);
        } else {
            entry.retryAfter = now + 1000;
        }
    }
    return entry.shader.Get();
}

extern "C" __declspec(dllexport) bool SKSEPlugin_Query(const SkseInterface* skse, PluginInfo* info)
{
    if (!skse || !info) {
        return false;
    }
    *info = { 1, "NativePBR", 99 };
    return !skse->isEditor && skse->runtimeVersion == supportedRuntime;
}

extern "C" __declspec(dllexport) bool SKSEPlugin_Load(const SkseInterface* skse)
{
    if (!skse || skse->isEditor || skse->runtimeVersion != supportedRuntime) {
        return false;
    }
    InitializeLog();
    Log("NativePBR 0.99-dev F ENB lighting: SKSE plugin loaded.\n");
    NativePbr::InitializeLightingSettings();
    if (skse->skseVersion && skse->queryInterface && skse->getPluginHandle) {
        const auto* messaging = static_cast<const SkseMessagingInterface*>(
            skse->queryInterface(messagingInterfaceId));
        if (messaging && messaging->version >= 1 && messaging->registerListener &&
            messaging->registerListener(skse->getPluginHandle(), "SKSE", OnSkseMessage)) {
            return true;
        }
    }
    Log("NativePBR: SKSE startup messaging unavailable; hooks and lighting menu stay disabled.\n");
    return true;
}
