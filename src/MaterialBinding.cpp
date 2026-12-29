#include "../src/PackedStem.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wincrypt.h>
#pragma comment(lib, "crypt32.lib")
#include <wrl/client.h>

#include "MaterialBinding.h"
#include "EnbTransition90.h"
#include "Temporal99.h"
#include "LampAuto90.h"
#include "RouteTrace60.h"
#include "BrdfLutData.h"
#include "DiffuseIrradiance.h"
#include "DynamicProbe.h"
#include "DynamicProbeBytecode.h"
#include "LightingSettings.h"
#include "NifMaterialReload.h"
#include "TextureReload.h"

#include <algorithm>
#include <mutex>
#include <intrin.h>
#include "History99.h"
#include "../vendor/MinHook/include/MinHook.h"
#include <cstring>
#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace NativePbr
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        constexpr UINT layoutSlot = 122;
        constexpr UINT irradianceSlot = layoutSlot - 1;
        constexpr std::array<UINT, 26> textureSlots{123, 124, 125, 126, 120, 119, 118, 117, 116, 115, 114, 113, 112, 111, 107, 108, 109, 110, 127, 106, 103, 104, 105, 101, 102, 100};
        constexpr UINT ambientIndex=20, enbSkyIndex=21, iblIndex=22;
        constexpr UINT ggxIndex = 19;
        constexpr UINT historyIndex = 18;
        static_assert(textureSlots[historyIndex] < D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
        constexpr UINT firstRoomReflectionIndex = 14;
        constexpr UINT dynamicProbeIndex = 4;
        constexpr UINT rainClockIndex = 5;
        constexpr UINT fuzzTextureIndex = 6;
        constexpr UINT coatColorIndex = 7;
        constexpr UINT coatNormalIndex = 8;
        constexpr UINT emissiveIndex = 9;
        constexpr UINT brdfLutIndex = 10;
        constexpr UINT bentNormalIndex = 11;
        constexpr UINT skyIndex = 12;
        constexpr UINT probeDistanceIndex = 13;
        constexpr UINT irradianceIndex = static_cast<UINT>(textureSlots.size());
        constexpr GUID liveCopyTag{0xc8e8bc90, 0xe401, 0x4a22, {0xa3,0x62,0x4a,0x13,0x0d,0x76,0x6c,0xf9}};
        constexpr std::uint32_t layoutMagic = 0x4E504252;
        // Keep this layout in sync with SkyrimPbr.hlsli.
        enum MaterialFlag : std::uint32_t
        {
            decodeBase = 1, liveDiffuse = 2, liveNormal = 4, liveEnvironment = 8,
            liveMask = 16, liveEnvScale = 32, disableMask = 64, decodeEnvironment = 128,
            encodeSceneColor = 256, useSceneEnvironment = 512, liveLighting = 1024,
            legacyEnvironment = 2048, diffuseProbe = 4096, legacyDiffuseProbe = 8192,
            dynamicProbe = 16384, surfaceLayers = 32768, lightingExtension = 65536, advancedLayers = 131072, fuzzTexture = 262144, heightMask = 524288,
            coatExtension = 1048576, coatColorTexture = 2097152, coatNormalTexture = 4194304, probeTransition = 8388608, emissiveTexture = 16777216,
            separateVertexOcclusion = 33554432, integratedDfg = 1u << 30, extendedSurface = 1u << 31
        };
        constexpr GUID shaderTag{0x6e288145, 0xbb86, 0x4e96, {0x97,0x29,0x93,0xc2,0xf1,0x5c,0x91,0x74}};
        constexpr GUID shaderIdTag{0x732e9c79, 0x102d, 0x4c20, {0xb3,0x4e,0xb5,0x38,0x42,0x11,0x90,0xb1}};
        constexpr unsigned debugViewShift = 26;
        constexpr GUID srgbViewTag{0xd02148bb, 0x0af5, 0x480c, {0xb4,0x5c,0x8c,0x50,0x10,0x48,0x7e,0x67}};
        constexpr GUID linearViewTag{0x8cabbad4, 0x6afc, 0x46d4, {0xbb,0x17,0x32,0x77,0xb7,0x68,0xe5,0x9a}};

        // Skyrim SE 1.5.97. Address Library IDs 305261, 304555, 524907, 524773.
        constexpr std::uintptr_t lightingTableRva = 0x1864de8;
        constexpr std::uintptr_t envmapMaterialTableRva = 0x185dc40;
        // Address Library ID 304562; verified against SkyrimSE 1.5.97 MSVC RTTI.
        constexpr std::uintptr_t hairTintMaterialTableRva = 0x185df88;
        constexpr std::uintptr_t rendererRva = 0x3028490;
        constexpr std::uintptr_t shadowStateRva = 0x3027eb0;
        constexpr std::uintptr_t setupMaterialRva = 0x12f2020;
        constexpr std::uintptr_t restoreMaterialRva = 0x12f2ba0;
        constexpr std::uintptr_t restoreTechniqueRva = 0x12f1240;
        constexpr std::size_t setupMaterialSlot = 4;
        constexpr std::size_t restoreMaterialSlot = 5;
        constexpr std::size_t restoreTechniqueSlot = 3;
        constexpr std::size_t textureNameOffset = 0x20;
        constexpr std::size_t rendererTextureOffset = 0x48;
        constexpr std::size_t rendererViewOffset = 0x10;
        constexpr std::size_t environmentMaskOffset = 0xa8;
        constexpr std::size_t diffuseTextureOffset = 0x48;
        constexpr std::size_t normalTextureOffset = 0x58;
        constexpr std::size_t environmentTextureOffset = 0xa0;
        constexpr std::size_t environmentScaleOffset = 0xb0;
        constexpr std::size_t rendererContextOffset = 0x50;
        constexpr std::size_t currentPixelShaderOffset = 0x350;
        constexpr std::size_t shaderInterfaceOffset = 0x08;

        using MaterialCall = void (*)(void*, const void*);
        using TechniqueCall = void (*)(void*, std::uint32_t);
        MaterialCall originalSetup;
        MaterialCall originalRestore;
        TechniqueCall originalTechniqueRestore;
        std::uintptr_t gameBase;
        LogFunction logMessage;
        std::atomic_bool reportedOrm;
        std::atomic_bool reportedMro;
        std::atomic_bool reportedRmaos;
        std::atomic_bool reportedViewFailure;
        char traceMaterial[512]{};
        bool traceLightBindings{};

        using ShaderView = ComPtr<ID3D11ShaderResourceView>;
        using ShaderViews = std::array<ShaderView, textureSlots.size() + 1>;
        using MaterialState = std::array<std::uint32_t, 4>;
        constexpr UINT firstResourceSlot = *std::min_element(textureSlots.begin(), textureSlots.end());
        constexpr UINT resourceSlotCount = *std::max_element(textureSlots.begin(), textureSlots.end()) - firstResourceSlot + 1;
        using ResourceSlots = std::array<ID3D11ShaderResourceView*, resourceSlotCount>;

        template<class F>
        void ForEachSlotRange(unsigned slots, F&& function)
        {
            while (slots) {
                const auto first = static_cast<UINT>(std::countr_zero(slots));
                const auto count = static_cast<UINT>(std::countr_one(slots >> first));
                function(first, count);
                slots &= ~(((1u << count) - 1u) << first);
            }
        }

        struct Configuration
        {
            MaterialState state{};
            LightingValues lighting{};
            ShaderView view;
            ComPtr<ID3D11Buffer> writable;
        };

        struct Binding
        {
            ComPtr<ID3D11Device> device;
            ComPtr<ID3D11DeviceContext> deviceContext;
            ShaderView brdfLut;
            bool brdfLutAttempted = false;
            std::array<Configuration, 24> configurations;
            std::size_t nextConfiguration = 0;
            Configuration* lastConfiguration = nullptr;
            ComPtr<ID3D11DeviceContext> context;
            ComPtr<ID3D11Buffer> rainClockBuffer;
            ShaderView rainClockView;
            ULONGLONG rainClockStep = 0;
            unsigned resourceSlots = 0;
            std::array<ShaderView, resourceSlotCount> previousResources;
            std::array<ShaderView, resourceSlotCount> installedResources;
            ComPtr<ID3D11PixelShader> previousShader;
            bool lamplighterRoute{};
            ID3D11PixelShader* installedShader = nullptr;
        };

        thread_local Binding binding;

        template<class T>
        T Field(const void* object, std::size_t offset)
        {
            return *reinterpret_cast<const T*>(static_cast<const unsigned char*>(object) + offset);
        }

        bool EndsWithAscii(std::string_view path, std::string_view suffix)
        {
            if (path.size() < suffix.size()) return false;
            path.remove_prefix(path.size() - suffix.size());
            for (std::size_t i = 0; i < suffix.size(); ++i) {
                const char c = path[i];
                const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
                if (lower != suffix[i]) return false;
            }
            return true;
        }

        DXGI_FORMAT LinearFormat(DXGI_FORMAT format)
        {
            switch (format) {
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM;
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM;
            case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8X8_UNORM;
            case DXGI_FORMAT_BC1_UNORM_SRGB: return DXGI_FORMAT_BC1_UNORM;
            case DXGI_FORMAT_BC2_UNORM_SRGB: return DXGI_FORMAT_BC2_UNORM;
            case DXGI_FORMAT_BC3_UNORM_SRGB: return DXGI_FORMAT_BC3_UNORM;
            case DXGI_FORMAT_BC7_UNORM_SRGB: return DXGI_FORMAT_BC7_UNORM;
            default: return format;
            }
        }

        ID3D11ShaderResourceView* ViewOf(const void* texture)
        {
            const auto renderTexture = texture ? Field<const void*>(texture, rendererTextureOffset) : nullptr;
            return renderTexture ? Field<ID3D11ShaderResourceView*>(renderTexture, rendererViewOffset) : nullptr;
        }

        D3D11_SHADER_RESOURCE_VIEW_DESC ViewDescription(ID3D11ShaderResourceView* view)
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            if (view) view->GetDesc(&desc);
            return desc;
        }

        bool NeedsSrgbDecode(DXGI_FORMAT format)
        {
            switch (format) {
            case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8X8_UNORM:
            case DXGI_FORMAT_BC1_UNORM:
            case DXGI_FORMAT_BC2_UNORM:
            case DXGI_FORMAT_BC3_UNORM:
            case DXGI_FORMAT_BC7_UNORM:
                return true;
            default:
                return false;
            }
        }

        // Prefer decoding before filtering when the resource exposes a compatible view.
        // Cache unsuccessful attempts instead of copying an entire typed texture.
        ShaderView SrgbColorView(ID3D11Device* device, ID3D11ShaderResourceView* source)
        {
            auto desc = ViewDescription(source);
            if (desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || !NeedsSrgbDecode(desc.Format)) return {};
            ShaderView view;
            UINT size = sizeof(ID3D11ShaderResourceView*);
            if (SUCCEEDED(source->GetPrivateData(srgbViewTag, &size, view.GetAddressOf()))) return view;
            switch (desc.Format) {
            case DXGI_FORMAT_R8G8B8A8_UNORM: desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; break;
            case DXGI_FORMAT_B8G8R8A8_UNORM: desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; break;
            case DXGI_FORMAT_B8G8R8X8_UNORM: desc.Format = DXGI_FORMAT_B8G8R8X8_UNORM_SRGB; break;
            case DXGI_FORMAT_BC1_UNORM: desc.Format = DXGI_FORMAT_BC1_UNORM_SRGB; break;
            case DXGI_FORMAT_BC2_UNORM: desc.Format = DXGI_FORMAT_BC2_UNORM_SRGB; break;
            case DXGI_FORMAT_BC3_UNORM: desc.Format = DXGI_FORMAT_BC3_UNORM_SRGB; break;
            case DXGI_FORMAT_BC7_UNORM: desc.Format = DXGI_FORMAT_BC7_UNORM_SRGB; break;
            default: return {};
            }
            ComPtr<ID3D11Resource> resource;
            source->GetResource(&resource);
            if (resource && SUCCEEDED(device->CreateShaderResourceView(resource.Get(), &desc, &view)) && view) {
                source->SetPrivateDataInterface(srgbViewTag, view.Get());
            } else {
                void* unavailable = nullptr;
                source->SetPrivateData(srgbViewTag, sizeof(unavailable), &unavailable);
            }
            return view;
        }

        #include "EnbCube.inl"
        #include "MeshLights93.inl"
        #include "Ggx75.inl"
        #include "EnbField80.inl"

        bool IsHdrEnvironment(DXGI_FORMAT format)
        {
            switch (format) {
            case DXGI_FORMAT_BC6H_UF16:
            case DXGI_FORMAT_BC6H_SF16:
            case DXGI_FORMAT_R16G16B16A16_FLOAT:
            case DXGI_FORMAT_R32G32B32A32_FLOAT:
            case DXGI_FORMAT_R11G11B10_FLOAT:
            case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
                return true;
            default:
                return false;
            }
        }

        // Consecutive draws in one cell use the same four slots. Revalidate
        // periodically so a changed or newly mounted DDS is still picked up.
        ComPtr<ID3D11ShaderResourceView> ResolveRoomMap(ID3D11Device* device, UINT slot, std::string_view path, UINT* lastMip = nullptr)
        {
            struct Entry {
                ComPtr<ID3D11Device> device;
                std::string path;
                ComPtr<ID3D11ShaderResourceView> view;
                ULONGLONG checked{};
                UINT lastMip{};
            };
            thread_local std::array<Entry, 4> entries;
            auto& entry = entries[slot];
            const auto now = GetTickCount64();
            if (entry.device.Get() == device && now - entry.checked < 16 && entry.path == path) {
                if (lastMip) *lastMip = entry.lastMip;
                return entry.view;
            }
            bool mounted = false;
            auto view = ReloadTexture(device, path, DXGI_FORMAT_UNKNOWN, TextureColorSpace::linear, true, true, &mounted,
                MissingTexturePolicy::useFallback);
            const auto desc = ViewDescription(view.Get());
            UINT levels = 0;
            if (desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE && IsHdrEnvironment(desc.Format)) {
                levels = desc.TextureCube.MipLevels;
                if (levels == UINT(-1)) {
                    ComPtr<ID3D11Resource> resource;
                    ComPtr<ID3D11Texture2D> texture;
                    view->GetResource(&resource);
                    D3D11_TEXTURE2D_DESC actual{};
                    if (resource && SUCCEEDED(resource.As(&texture))) texture->GetDesc(&actual);
                    levels = actual.MipLevels > desc.TextureCube.MostDetailedMip ?
                        actual.MipLevels - desc.TextureCube.MostDetailedMip : 0u;
                }
            }
            if (levels < 2 || levels > 32) view.Reset();
            entry.device = device;
            entry.path.assign(path);
            entry.view = view;
            entry.lastMip = view ? levels - 1u : 0u;
            if (lastMip) *lastMip = entry.lastMip;
            entry.checked = now;
            return view;
        }


        ComPtr<ID3D11ShaderResourceView> LinearMask(ID3D11Device* device, ID3D11DeviceContext* context,
            ID3D11ShaderResourceView* source, D3D11_SHADER_RESOURCE_VIEW_DESC desc)
        {
            ComPtr<ID3D11ShaderResourceView> view;
            UINT storedSize = sizeof(ID3D11ShaderResourceView*);
            if (SUCCEEDED(source->GetPrivateData(linearViewTag, &storedSize, view.GetAddressOf())) && view) {
                return view;
            }
            ComPtr<ID3D11Resource> resource;
            source->GetResource(&resource);
            if (!resource) return {};
            desc.Format = LinearFormat(desc.Format);
            if (FAILED(device->CreateShaderResourceView(resource.Get(), &desc, &view))) {
                // A typed sRGB resource may reject a linear view. Keep its format
                // family and copy the encoded texels and mip chain on the GPU.
                ComPtr<ID3D11Texture2D> texture;
                if (FAILED(resource.As(&texture))) return {};
                D3D11_TEXTURE2D_DESC textureDesc{};
                texture->GetDesc(&textureDesc);
                if (textureDesc.ArraySize != 1 || textureDesc.SampleDesc.Count != 1) return {};
                textureDesc.Format = desc.Format;
                textureDesc.Usage = D3D11_USAGE_DEFAULT;
                textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                textureDesc.CPUAccessFlags = 0;
                textureDesc.MiscFlags = 0;
                ComPtr<ID3D11Texture2D> copy;
                if (FAILED(device->CreateTexture2D(&textureDesc, nullptr, &copy)) ||
                    FAILED(device->CreateShaderResourceView(copy.Get(), &desc, &view))) return {};
                context->CopyResource(copy.Get(), texture.Get());
            }
            source->SetPrivateDataInterface(linearViewTag, view.Get());
            return view;
        }

        ShaderView NamedMaskView(ID3D11Device* device, ID3D11DeviceContext* context,
            ID3D11ShaderResourceView* source)
        {
            if (!source) return {};
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            source->GetDesc(&desc);
            if (desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D) return {};
            return LinearFormat(desc.Format) == desc.Format ? ShaderView(source) :
                LinearMask(device, context, source, desc);
        }

        ShaderView RainClockView(ID3D11DeviceContext* context, ID3D11Device* device)
        {
            // Animation time varies independently of the material-state cache.
            if (!binding.rainClockBuffer) {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = sizeof(float);
                desc.Usage = D3D11_USAGE_DYNAMIC;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                if (FAILED(device->CreateBuffer(&desc, nullptr, &binding.rainClockBuffer))) return {};
                D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
                srv.Format = DXGI_FORMAT_R32_FLOAT;
                srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                srv.Buffer.NumElements = 1;
                if (FAILED(device->CreateShaderResourceView(binding.rainClockBuffer.Get(), &srv, &binding.rainClockView))) {
                    binding.rainClockBuffer.Reset();
                    return {};
                }
                binding.rainClockStep = ~0ull;
            }
            const auto step = GetTickCount64() / 16;
            if (step != binding.rainClockStep) {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (FAILED(context->Map(binding.rainClockBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return {};
                *static_cast<float*>(mapped.pData) = float(step % 125) / 125.f;
                context->Unmap(binding.rainClockBuffer.Get(), 0);
                binding.rainClockStep = step;
            }
            return binding.rainClockView;
        }

        ID3D11ShaderResourceView* BrdfLutView(ID3D11Device* device)
        {
            if (binding.brdfLutAttempted) return binding.brdfLut.Get();
            binding.brdfLutAttempted = true;
            static_assert(std::size(brdfLutPixels) == brdfLutSize * brdfLutSize);
            const D3D11_TEXTURE2D_DESC desc{brdfLutSize, brdfLutSize, 1, 1, DXGI_FORMAT_R16G16_FLOAT,
                {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
            const D3D11_SUBRESOURCE_DATA texels{brdfLutPixels, brdfLutSize * sizeof(std::uint32_t), 0};
            ComPtr<ID3D11Texture2D> texture;
            if (SUCCEEDED(device->CreateTexture2D(&desc, &texels, &texture)))
                device->CreateShaderResourceView(texture.Get(), nullptr, &binding.brdfLut);
            return binding.brdfLut.Get();
        }

        ID3D11Device* DeviceForContext(ID3D11DeviceContext* context)
        {
            if (binding.deviceContext.Get() != context) {
                ComPtr<ID3D11Device> device;
                context->GetDevice(&device);
                if (!device) return nullptr;
                // Context-local dynamic buffers must never cross command streams.
                {
                    binding.configurations = {};
                    binding.nextConfiguration = 0;
                    binding.lastConfiguration = nullptr;
                    binding.brdfLut.Reset();
                    binding.brdfLutAttempted = false;
                    binding.rainClockBuffer.Reset();
                    binding.rainClockView.Reset();
                    binding.device = std::move(device);
                }
                binding.deviceContext = context;
            }
            return binding.device.Get();
        }

        bool BindMaterialState(ID3D11DeviceContext* context, ID3D11Device* device,
            MaterialState state, ShaderViews& views, LightingValues lighting)
        {
            RestoreNamedMask();
            if (state[1] != 0) {
                if (!MaterialPreviewBypassed()) {
                    views[brdfLutIndex] = BrdfLutView(device);
                    if (views[brdfLutIndex]) state[2] |= integratedDfg;
                }
                if ((state[2] & dynamicProbe) == 0) lighting[31] = 0.f;
                if (lighting[11] > 0.f || lighting[28] > 0.f) {
                    views[rainClockIndex] = RainClockView(context, device);
                    if (!views[rainClockIndex]) lighting[11] = lighting[28] = 0.f;
                }
                if (lighting[10] > 0.f || lighting[11] > 0.f || lighting[12] > 0.f || lighting[13] > 0.f ||
                    lighting[28] > 0.f)
                    state[2] |= surfaceLayers;
                if (std::any_of(lighting.begin() + 20, lighting.begin() + 32, [](float value) { return value != 0.f; }))
                    state[2] |= advancedLayers;
                if (lighting[18] > 0.f && (lighting[32] != 1.f || lighting[33] != 1.f ||
                    lighting[34] != 1.f || lighting[35] != 0.04f ||
                    (state[2] & (coatColorTexture | coatNormalTexture)) != 0))
                    state[2] |= coatExtension;
                if (lighting[15] > 0.f || lighting[16] != 1.f || lighting[17] != 0.04f || lighting[18] > 0.f)
                    state[2] |= lightingExtension;
            } else {
                std::fill(lighting.begin() + 10, lighting.begin() + 16, 0.f);
                lighting[16] = 1.f;
                lighting[17] = 0.04f;
                std::fill(lighting.begin() + 18, lighting.end(), 0.f);
            }
            if (HasLightingAdjustment(lighting)) state[2] |= liveLighting;
            // The shader reads the original NIF scale from its own constants.
            if ((state[2] & liveEnvScale) == 0) state[3] = 0;
            const auto matches = [&](const Configuration& entry) {
                return entry.view && entry.state == state && entry.lighting == lighting;
            };
            auto* configuration = binding.lastConfiguration;
            if (!configuration || !matches(*configuration)) {
                const auto found = std::find_if(binding.configurations.begin(), binding.configurations.end(), matches);
                configuration = found == binding.configurations.end() ? nullptr : &*found;
            }
            if (!configuration) {
                configuration = &binding.configurations[binding.nextConfiguration];
                D3D11_BUFFER_DESC desc{};
                std::array<MaterialState, 1 + std::tuple_size_v<LightingValues> / 4> data{};
                data[0] = state;
                // Only the vertex AO control uses an inverted shader representation.
                auto shaderLighting = lighting;
                shaderLighting[9] = 1.f - shaderLighting[9];
                std::memcpy(data.data() + 1, shaderLighting.data(), sizeof(shaderLighting));
                desc.ByteWidth = static_cast<UINT>(sizeof(data));

                // Only reuse on the immediate context. DISCARD keeps earlier draws intact.
                bool updated = false;
                const bool immediate = context->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
                if (immediate && configuration->writable) {
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    auto* buffer = configuration->writable.Get();
                    if (SUCCEEDED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                        std::memcpy(mapped.pData, data.data(), sizeof(data));
                        context->Unmap(buffer, 0);
                        configuration->state = state;
                        configuration->lighting = lighting;
                        updated = true;
                    }
                }
                if (!updated) {
                    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    const D3D11_SUBRESOURCE_DATA initial{data.data(), 0, 0};
                    D3D11_SHADER_RESOURCE_VIEW_DESC layout{};
                    layout.Format = DXGI_FORMAT_R32G32B32A32_UINT;
                    layout.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                    layout.Buffer.NumElements = static_cast<UINT>(data.size());
                    const auto create = [&](bool dynamic) {
                        desc.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE;
                        desc.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
                        ComPtr<ID3D11Buffer> buffer;
                        ShaderView view;
                        if (FAILED(device->CreateBuffer(&desc, &initial, &buffer)) ||
                            FAILED(device->CreateShaderResourceView(buffer.Get(), &layout, &view))) return false;
                        if (!dynamic) buffer.Reset();
                        *configuration = {state, lighting, std::move(view), std::move(buffer)};
                        return true;
                    };
                    if ((!immediate || !create(true)) && !create(false)) return false;
                }
                if (traceMaterial[0] && logMessage) {
                    static thread_local unsigned misses{}, writes{};
                    writes += updated;
                    ++misses;
                    if ((misses & (misses-1)) == 0) {
                        char message[128]{};
                        std::snprintf(message,sizeof(message),"Config91 misses=%u reused=%u created=%u\n",misses,writes,misses-writes);
                        logMessage(message);
                    }
                }
                binding.nextConfiguration = (binding.nextConfiguration + 1) % binding.configurations.size();
            }
            binding.lastConfiguration = configuration;
            binding.context = context;
            // The ENB path can overwrite pixel constant buffers after SetupMaterial.
            const auto install = [](UINT slot, ID3D11ShaderResourceView* view) {
                if (!view) return;
                const UINT index = slot - firstResourceSlot;
                binding.installedResources[index] = view;
                binding.resourceSlots |= 1u << index;
            };
            install(layoutSlot, configuration->view.Get());
            install(irradianceSlot, views[irradianceIndex].Get());
            for (UINT index = 0; index < textureSlots.size(); ++index) {
                install(textureSlots[index], views[index].Get());
            }
            const unsigned requestedSlots = std::exchange(binding.resourceSlots, 0u);
            constexpr unsigned privateInputs =
                (1u << (layoutSlot - firstResourceSlot)) |
                (1u << (textureSlots[brdfLutIndex] - firstResourceSlot)) |
                (1u << (textureSlots[rainClockIndex] - firstResourceSlot));
            bool accepted = true;
            ForEachSlotRange(requestedSlots, [&](UINT first, UINT count) {
                ResourceSlots previous, installed;
                context->PSGetShaderResources(firstResourceSlot + first, count, previous.data());
                unsigned changed = 0;
                for (UINT offset = 0; offset < count; ++offset) {
                    const UINT index = first + offset;
                    auto& desired = binding.installedResources[index];
                    installed[offset] = desired.Get();
                    if (previous[offset] == installed[offset]) {
                        // PSGet adds a reference even when the requested view is already bound.
                        // We did not change this slot, so we must not claim it or restore it.
                        previous[offset]->Release();
                        desired.Reset();
                    } else {
                        binding.previousResources[index].Attach(previous[offset]);
                        changed |= 1u << offset;
                    }
                }
                binding.resourceSlots |= changed << first;
                if (changed == ((1u << count) - 1u)) {
                    context->PSSetShaderResources(firstResourceSlot + first, count, installed.data());
                } else {
                    ForEachSlotRange(changed, [&](UINT subFirst, UINT subCount) {
                        context->PSSetShaderResources(firstResourceSlot + first + subFirst,
                            subCount, installed.data() + subFirst);
                    });
                }
                // D3D11 can silently bind null when an SRV overlaps an active output.
                // Record the actual null so rollback can restore the previous input.
                ForEachSlotRange(changed & ~(privateInputs >> first), [&](UINT subFirst, UINT subCount) {
                    ResourceSlots actual{};
                    context->PSGetShaderResources(firstResourceSlot + first + subFirst, subCount, actual.data());
                    for (UINT offset = 0; offset < subCount; ++offset) {
                        auto& desired = binding.installedResources[first + subFirst + offset];
                        if (actual[offset] != desired.Get()) {
                            accepted = false;
                            if (!actual[offset]) desired.Reset();
                        }
                        if (actual[offset]) actual[offset]->Release();
                    }
                });
            });
            if (!accepted) RestoreNamedMask();
            return accepted;
        }

        bool WantsRoomCubemapBindings(const LightingValues& lighting)
        {
            // Only bypass exact CPU-visible gates of ShadeSkyrimPbr::useReflection.
            // Do not infer the shader's inherited EnvmapData or MaterialData.
            return lighting[63] > 0.f && lighting[1] > 0.f &&
                !(lighting[39] > 0.f && lighting[39] <= 1.f);
        }

        const void* ActiveShaderRecord()
        {
            return Field<const void*>(reinterpret_cast<const void*>(gameBase + shadowStateRva),
                currentPixelShaderOffset);
        }

        bool RefreshExistingTexture(ID3D11DeviceContext* context, ID3D11ShaderResourceView* original,
            ID3D11ShaderResourceView* updated)
        {
            if (!original || !updated) return false;
            // Passing the same view (and therefore resource) to CopyResource is
            // invalid, and storing it as its own private-data interface leaks it.
            if (original == updated) return true;
            ShaderView last;
            UINT size = sizeof(ID3D11ShaderResourceView*);
            if (SUCCEEDED(original->GetPrivateData(liveCopyTag, &size, last.GetAddressOf())) &&
                last.Get() == updated) return true;
            ComPtr<ID3D11Resource> destinationResource, sourceResource;
            original->GetResource(&destinationResource);
            updated->GetResource(&sourceResource);
            ComPtr<ID3D11Texture2D> destination, source;
            if (!destinationResource || !sourceResource) return false;
            // Distinct linear/sRGB views may alias exactly the same texture.
            if (destinationResource.Get() == sourceResource.Get()) return true;
            if (FAILED(destinationResource.As(&destination)) || FAILED(sourceResource.As(&source))) return false;
            D3D11_TEXTURE2D_DESC a{}, b{};
            destination->GetDesc(&a);
            source->GetDesc(&b);
            if (a.Usage != D3D11_USAGE_DEFAULT || a.Width != b.Width || a.Height != b.Height ||
                a.MipLevels != b.MipLevels || a.ArraySize != b.ArraySize ||
                a.SampleDesc.Count != b.SampleDesc.Count || a.SampleDesc.Quality != b.SampleDesc.Quality ||
                LinearFormat(a.Format) != LinearFormat(b.Format)) return false;
            context->CopyResource(destination.Get(), source.Get());
            InvalidateDiffuseIrradiance(original);
            original->SetPrivateDataInterface(liveCopyTag, updated);
            return true;
        }

        bool ShaderIsOurs(ID3D11PixelShader* shader)
        {
            std::uint32_t magic = 0;
            UINT size = sizeof(magic);
            return shader && SUCCEEDED(shader->GetPrivateData(shaderTag, &size, &magic)) && magic == layoutMagic;
        }


        // Diagnostic only: inspect the API-visible draw bindings, never read provider memory or bind anything.
        // A non-null slot is not evidence of a compatible payload, of ownership, or of an extra light.
        void TraceExternalLightingBindings(const void* material, std::string_view mask, ID3D11DeviceContext* context,
            bool named, bool recordMatches, bool replacement)
        {
            if (!traceLightBindings || !traceMaterial[0] || mask.find(traceMaterial) == std::string_view::npos) return;
            static thread_local std::array<std::array<std::size_t, 4>, 64> seen{};
            static thread_local std::size_t used{};
            if (used == seen.size()) return;
            const auto identity = std::hash<std::string_view>{}(mask);
            const auto materialId = reinterpret_cast<std::size_t>(material);
            using Key = std::array<std::size_t,3>;
            static thread_local Trace60::Throttle<Key,64> throttle;
            const std::size_t decision = (named ? 4u : 0u) | (recordMatches ? 2u : 0u) | (replacement ? 1u : 0u);
            if (!throttle.Allow({identity, materialId, decision}, GetTickCount64(), 250)) return;
            ComPtr<ID3D11Buffer> cb2, cb13;
            context->PSGetConstantBuffers(2, 1, cb2.GetAddressOf());
            context->PSGetConstantBuffers(13, 1, cb13.GetAddressOf());
            const auto size = [](ID3D11Buffer* buffer) {
                D3D11_BUFFER_DESC desc{};
                if (buffer) buffer->GetDesc(&desc);
                return desc.ByteWidth;
            };
            std::array<ID3D11ShaderResourceView*, 4> borrowed{};
            context->PSGetShaderResources(33, static_cast<UINT>(borrowed.size()), borrowed.data());
            std::array<unsigned, 4> dims{};
            for (std::size_t i = 0; i < borrowed.size(); ++i) {
                ComPtr<ID3D11ShaderResourceView> view;
                view.Attach(borrowed[i]); // releases the reference returned by PSGetShaderResources
                D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
                if (view) view->GetDesc(&desc);
                dims[i] = static_cast<unsigned>(desc.ViewDimension);
            }
            const auto bytes2 = size(cb2.Get()), bytes13 = size(cb13.Get());
            const auto shape = (static_cast<std::size_t>(dims[0]) << 24) | (static_cast<std::size_t>(dims[1]) << 16) |
                (static_cast<std::size_t>(dims[2]) << 8) | static_cast<std::size_t>(dims[3]);
            const std::array<std::size_t, 4> key{identity, materialId,
                (static_cast<std::size_t>(bytes2) << 32) | bytes13,
                (shape << 3) | (named ? 4u : 0u) | (recordMatches ? 2u : 0u) | (replacement ? 1u : 0u)};
            if (std::find(seen.begin(), seen.begin() + used, key) != seen.begin() + used) return;
            seen[used++] = key;
            char text[1152]{};
            std::snprintf(text, sizeof(text),
                "LightBridge55: mask=%.*s named=%u record=%u replacement=%u b2-bytes=%u b13-bytes=%u t33-36-dim=%u,%u,%u,%u\n",
                static_cast<int>(std::min<std::size_t>(mask.size(), 840)), mask.data(),
                named ? 1u : 0u, recordMatches ? 1u : 0u, replacement ? 1u : 0u,
                bytes2, bytes13, dims[0], dims[1], dims[2], dims[3]);
            logMessage(text);
        }

        void TraceMaterial(const char* name, ID3D11PixelShader* shader, bool replacement)
        {
            if (!traceMaterial[0] || std::string_view(name).find(traceMaterial) == std::string_view::npos) return;
            unsigned char id[16]{};
            UINT size = sizeof(id);
            const bool hasId = shader && SUCCEEDED(shader->GetPrivateData(shaderIdTag, &size, id)) && size == sizeof(id);
            std::string identifier = "(unknown)";
            if (hasId) {
                constexpr char hex[] = "0123456789abcdef";
                identifier.clear();
                for (const unsigned char byte : id) {
                    identifier += hex[byte >> 4];
                    identifier += hex[byte & 15];
                }
            }
            thread_local std::unordered_set<std::string> reported;
            if (!reported.insert(std::string(name) + "|" + identifier + (replacement ? "|1" : "|0")).second) return;
            char message[720]{};
            std::snprintf(message, sizeof(message), "NativePBR trace: mask=%s shader=%s replacement=%s\n",
                name, identifier.c_str(), replacement ? "yes" : "no");
            logMessage(message);
        }

        void TraceMaterialState(const void* material, std::string_view mask, const MaterialState& state,
            const ShaderViews& views)
        {
            if (!traceMaterial[0] || mask.find(traceMaterial) == std::string_view::npos) return;
            struct DrawState
            {
                MaterialState parameters;
                std::array<ID3D11ShaderResourceView*, 4> textures;
                bool operator==(const DrawState&) const = default;
            };
            const DrawState current{state, {views[0].Get(), views[1].Get(), views[2].Get(), views[3].Get()}};
            thread_local std::unordered_map<const void*, DrawState> tracedStates;
            auto [entry, first] = tracedStates.try_emplace(material, current);
            if (!first && entry->second == current) return;
            entry->second = current;
            char message[720]{};
            std::snprintf(message, sizeof(message),
                "NativePBR draw: mask=%.*s pbr=%s scale=%.4g live=%02x views=%p,%p,%p,%p\n",
                static_cast<int>(mask.size()), mask.data(), state[1] ? "yes" : "no",
                static_cast<double>(std::bit_cast<float>(state[3])),
                state[2] & ~(decodeBase | decodeEnvironment | encodeSceneColor | useSceneEnvironment),
                static_cast<void*>(current.textures[0]), static_cast<void*>(current.textures[1]),
                static_cast<void*>(current.textures[2]), static_cast<void*>(current.textures[3]));
            logMessage(message);
        }

        #include "DrawTrace64.inl"
        #include "History99.inl"

        void SetupMaterial(void* shader, const void* material)
        {
            traceThisMaterial = false;
            RestoreNamedMask();
            originalSetup(shader, material);
            if (!material) return;
            const auto materialTable = Field<std::uintptr_t>(material, 0);
            if (materialTable == gameBase + hairTintMaterialTableRva) {
                // HairTint is a distinct native technique. Never bind Envmap/PBR resources
                // or substitute a shader for it; this also preserves an installed ENB pass.
                const auto texture = Field<const void*>(material, diffuseTextureOffset);
                const auto name = texture ? Field<const char*>(texture, textureNameOffset) : nullptr;
                ObserveMaterialDiagnostic({}, name ? name : "", {}, 0, "毛发染色（Hair Tint）：保留原渲染",
                    0.f, 0.f, "不替换着色器或贴图");
                return;
            }
            if (materialTable != gameBase + envmapMaterialTableRva) return;
            constexpr std::array offsets{diffuseTextureOffset, normalTextureOffset,
                environmentTextureOffset, environmentMaskOffset};
            std::array<ID3D11ShaderResourceView*, 4> originalViews{};
            std::array<std::string_view, 4> paths{};
            for (std::size_t index = 0; index < offsets.size(); ++index) {
                const auto texture = Field<const void*>(material, offsets[index]);
                if (!texture) continue;
                if (const auto name = Field<const char*>(texture, textureNameOffset)) paths[index] = name;
                originalViews[index] = ViewOf(texture);
            }
            auto layout = MaskLayoutFromPath(paths[3]);
            const float originalScale = Field<float>(material, environmentScaleOffset);
            auto sourcePaths = paths;
            const auto textureSetPath = [material](unsigned slot) -> std::string_view {
                const auto set = Field<const void*>(material, 0x78);
                if (!set) return {};
                using GetPath = const char* (*)(const void*, unsigned);
                const auto getPath = Field<GetPath*>(set, 0)[0x25];
                const char* name = getPath(set, slot);
                return name ? name : "";
            };
            // A fallback SRV/name may hide a named texture explicitly assigned by the NIF.
            const auto nifMask = layout == MaskLayout::none ? textureSetPath(5) : std::string_view{};
            const bool resolveNifMask = MaskLayoutFromPath(nifMask) != MaskLayout::none;
            if (resolveNifMask) {
                layout = MaskLayoutFromPath(nifMask);
                sourcePaths[3] = nifMask;
            }
            const NifMaterial* edited = nullptr;
            if (HasNifMaterialOverrides()) {
                const auto liveEmissivePath = textureSetPath(2);
                edited = FindReloadedNifMaterial(paths, originalScale, liveEmissivePath);
                if (!edited && Field<const void*>(material, 0x78)) {
                    // The engine can bind a default resource for an empty NIF slot.
                    constexpr std::array slots{0u, 1u, 4u, 5u};
                    for (std::size_t i = 0; i < slots.size(); ++i)
                        sourcePaths[i] = textureSetPath(slots[i]);
                    edited = FindReloadedNifMaterial(sourcePaths, originalScale, liveEmissivePath);
                }
            }
            LightingValues lighting{};
            const bool tuningOnly = layout == MaskLayout::none && !edited;
            if (tuningOnly) {
                lighting = GetLightingValues({});
                ObserveMaterialDiagnostic(paths[3], paths[0], paths[2], 0, "普通环境材质", originalScale, 0.f,
                    paths[3].empty() ? "缺少环境遮罩" : "遮罩未使用 NativePBR 命名");
                if (!HasLightingAdjustment(lighting, false)) return;
            }
            const auto record = ActiveShaderRecord();
            auto* activeShader = record ? Field<ID3D11PixelShader*>(record, shaderInterfaceOffset) : nullptr;
            auto* context = Field<ID3D11DeviceContext*>(reinterpret_cast<const void*>(gameBase + rendererRva),
                rendererContextOffset);
            if (!context) return;
            ID3D11PixelShader* drawShader = nullptr;
            ComPtr<ID3D11PixelShader> previousShader;
            const bool recordOurs = ShaderIsOurs(activeShader);
            if (tuningOnly && !recordOurs) return;
            if (activeShader) context->PSGetShader(&previousShader, nullptr, nullptr);
            const bool matchesBinding = activeShader && previousShader.Get() == activeShader;
            const bool ours = recordOurs && matchesBinding;
            auto* device = DeviceForContext(context);
            if (!device) return;
            if (tuningOnly) {
                ShaderViews views{};
                if (matchesBinding) BindMaterialState(context, device, {layoutMagic, 0, 0, 0}, views, lighting);
                return;
            }
            const auto technique = record ? Field<std::uint32_t>(record, 0) : 0;
            ArmDrawTrace(context, resolveNifMask ? nifMask : paths[3], technique, activeShader, previousShader.Get());
            const bool namedCandidate = layout != MaskLayout::none ||
                (edited && edited->environmentMap && MaskLayoutFromPath(edited->paths[3]) != MaskLayout::none);
            const bool nativeApproval = matchesBinding && (ours || (namedCandidate && CanReplaceTechnique(technique, activeShader)));
            const bool lamplighterRoute = !nativeApproval && namedCandidate &&
                ((matchesBinding && CanRouteLamplighterMaterial(technique, activeShader)) ||
                 CanRouteLampOverlay(technique, activeShader, previousShader.Get()));
            const bool replacement = nativeApproval || lamplighterRoute;
            if (MaterialTraceEnabled() && !paths[3].empty()) {
                TraceMaterial(paths[3].data(), previousShader.Get(), replacement);
                TraceExternalLightingBindings(material, paths[3], context, namedCandidate, matchesBinding, replacement);
            }

            constexpr std::array<std::uint32_t, 4> textureFlags{liveDiffuse, liveNormal, liveEnvironment, liveMask};
            ShaderViews views{};
            std::uint32_t flags = 0;
            auto diffusePath = paths[0];
            auto environmentPath = paths[2];
            auto maskPath = resolveNifMask ? nifMask : paths[3];
            for (std::size_t index = 0; index < offsets.size(); ++index) {
                const bool changedPath = replacement && edited && !SameTexturePath(edited->paths[index], sourcePaths[index]);
                const std::string_view selected = changedPath ? std::string_view(edited->paths[index]) :
                    (index == 3 && resolveNifMask ? nifMask : paths[index]);
                if (selected.empty()) continue;
                const auto selectedLayout = index == 3 && changedPath ? MaskLayoutFromPath(selected) : layout;
                const bool dataTexture = replacement &&
                    (index == 1 || (index == 3 && selectedLayout != MaskLayout::none));
                const bool readNifMask = replacement && index == 3 && resolveNifMask;
                if (index == 3 && resolveNifMask && !replacement) continue;
                bool mounted = false;
                views[index] = ReloadTexture(device, selected, readNifMask ? DXGI_FORMAT_UNKNOWN : ViewDescription(originalViews[index]).Format,
                    dataTexture ? TextureColorSpace::linear : TextureColorSpace::preserve, index == 2, changedPath || readNifMask,
                    (readNifMask || (index == 3 && dataTexture && !originalViews[3])) ? &mounted : nullptr,
                    MissingTexturePolicy::keepPrevious, index == 3 && dataTexture && (resolveNifMask || !originalViews[3]));
                if (views[index]) {
                    if (!replacement && !RefreshExistingTexture(context, originalViews[index], views[index].Get())) continue;
                    flags |= textureFlags[index];
                    if (index == 0) diffusePath = selected;
                    if (index == 2) environmentPath = selected;
                    if (index == 3) {
                        layout = selectedLayout;
                        maskPath = selected;
                    }
                }
            }
            if (!replacement) {
                ObserveMaterialDiagnostic(maskPath, diffusePath, environmentPath,
                    technique, "沿用游戏着色器", originalScale, 0.f,
                    !activeShader ? "未取得当前 Lighting 像素着色器" :
                    !matchesBinding ? "D3D11 已绑定其他像素着色器" :
                    !namedCandidate ? "遮罩未使用 NativePBR 命名" :
                    !HasReplacementTechnique(technique) ? "当前 Lighting 技法无已验证的替换着色器" :
                    "原始着色器 ID 与已验证变体不匹配");
                if (flags) {
                    TraceMaterialState(material, paths[3].empty() ? paths[0] : paths[3],
                        {layoutMagic, 0, flags, std::bit_cast<std::uint32_t>(originalScale)}, views);
                }
                return;
            }
            float scale = originalScale;
            const char* reflectionStatus = "";
            const char* emissionStatus = "";
            PbrDrawDiagnostic pbr{};
            unsigned sceneBits = 0;
            bool expandedMeshLights = false;
            if (edited) {
                scale = edited->scale;
                if (!edited->environmentMap || (!sourcePaths[2].empty() && edited->paths[2].empty())) scale = 0.f;
                if (!edited->environmentMap || edited->paths[3].empty()) {
                    flags = (flags & ~liveMask) | disableMask;
                    views[3].Reset();
                    layout = MaskLayout::none;
                }
                if (scale != originalScale) flags |= liveEnvScale;
            }
            if (layout != MaskLayout::none) {
                if (!views[1] && originalViews[1]) {
                    const auto normalFormat = ViewDescription(originalViews[1]).Format;
                    if (normalFormat != LinearFormat(normalFormat)) {
                        views[1] = NamedMaskView(device, context, originalViews[1]);
                        if (views[1]) flags |= liveNormal;
                    }
                }
                if (!views[3] && !resolveNifMask) views[3] = NamedMaskView(device, context, originalViews[3]);
                if (views[3]) {
                    const auto baseFormat = ViewDescription(originalViews[0]).Format;

                    MaterialMaps maps;
                    NifLayerPaths layers{};
                    for (unsigned slot : {6u, 7u, 3u}) {
                        const auto path = textureSetPath(slot);
                        if (EndsWithAscii(path, "_bent.dds")) layers.bentNormal = path;
                        else if (slot == 3u) continue;
                        else if (EndsWithAscii(path, "_fuzz.dds")) layers.fuzz = path;
                        else if (EndsWithAscii(path, "_coat.dds")) layers.coatColor = path;
                        else if (EndsWithAscii(path, "_coat_n.dds")) layers.coatNormal = path;
                    }
                    lighting = GetLightingValues(maskPath, &maps, diffusePath, layers);
                    // Keep the low byte for the mask and bits 8/9 for Lamplighter.
                    if (!MaterialPreviewBypassed() && VerifiedEnbBase93()) {
                        static const bool upscaler = GetModuleHandleW(L"SkyrimUpscaler.dll") != nullptr;
                        if (maps.exteriorAA && upscaler) sceneBits |= 1024u;
                        sceneBits |= maps.daylight << 16;
                        expandedMeshLights = maps.expandedMeshLights;
                    }
                    auto* environment = views[2] ? views[2].Get() : originalViews[2];
                    auto environmentView = ViewDescription(environment);
                    bool enbActive = false;
                    if (maps.enbCube && replacement && !views[2] && !edited && lighting[58] == 0.f &&
                        (environmentView.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE || !environment) &&
                        !IsHdrEnvironment(environmentView.Format) && !EndsWithAscii(environmentPath, "_ibl.dds") &&
                        (lighting[39] > 0.f ? lighting[39] > 1.f : scale > 0.f) && lighting[1] > 0.f) {
                        if (auto* cube = EnbCubeView(context, device, environmentView)) {
                            views[2] = cube;
                            flags |= liveEnvironment;
                            lighting[58] = 4.f; // internal mode with the extra SRV parameters at element 27
                            if (maps.enbExposure) views[historyIndex] = EnbHistoryView(context, cube);
                            lighting[104] = views[historyIndex] ? 1.f : 0.f;
                            lighting[105] = maps.enbIndirect ? EnbIndirectWeight(EnbModuleForContext(context)) : 0.f;
                            lighting[106] = maps.enbFilter ? 1.f : 0.f;
                            const auto enbBase = EnbModuleForContext(context);
                            if (maps.enbFilter && maps.enbGgx) {
                                views[ggxIndex] = Filter75(EnbInnerContext(context),cube);
                                if (views[ggxIndex]) lighting[106] = 2.f;
                            }
                            lighting[107] = float(Features75(enbBase, maps.enbIndirect, maps.enbExposure,
                                maps.enbLamp, maps.enbMaterials));
                            if (maps.enbIndirect && (maps.enbAmbient || maps.enbSky || maps.enbIbl))
                                lighting[107] += float(Fields80(EnbInnerContext(context),enbBase,views,
                                    maps.enbAmbient,maps.enbSky,maps.enbIbl));

                            if (views[ambientIndex] || views[iblIndex] || views[23]) {
                                static thread_local EnbTransition90 transition;
                                const auto flag=[enbBase](unsigned offset) {
                                    return *reinterpret_cast<const unsigned*>(enbBase+offset)==1;
                                };
                                const unsigned scene=unsigned(flag(0x63b45c)) | (unsigned(flag(0x63b394))<<1);
                                const auto reject=transition.Reject(GetTickCount64(),scene | (views[ambientIndex] ? 4u : 0u) | (views[iblIndex] ? 8u : 0u),flag(0x427cb0));
                                lighting[107]+=float(reject<<17);
                            }
                            // ENB generates regular mips. Soften fine details compared to GGX-prefiltered assets.
                            if (!maps.authoredMipCurve) lighting[59] = -0.22f;
                            // Room maps have independent origins. Only the observer cube skips box projection.
                            enbActive = true;
                        }
                    }
                    // SSR belongs to screen-space lighting, including named materials
                    // using a local probe or an authored cubemap. Do not override that cube.
                    if (const auto verified=VerifiedEnbBase93(); verified && !MaterialPreviewBypassed()) {
                        ComPtr<ID3D11DeviceContext> raw;
                        if(EnbModuleForContext(context))raw=EnbInnerContext(context);
                        else if(originalViews[0]){
                            ComPtr<ID3D11Device> owner;
                            originalViews[0]->GetDevice(&owner);
                            if(owner)owner->GetImmediateContext(&raw);
                        }
                        static bool traced=false;
                        if(!traced){
                            History99::Trace("bridge/context",enbActive,EnbModuleForContext(context)!=0);
                            History99::Trace("raw/filter",raw!=nullptr,maps.enbFilter);
                            traced=true;
                        }
                        if (!enbActive && raw && maps.enbIndirect) {
                            const auto fields=Fields80(raw.Get(),verified,views,maps.enbAmbient,maps.enbSky,maps.enbIbl);
                            if(fields){
                                static thread_local EnbTransition90 transition;
                                const auto on=[verified](unsigned off){return *reinterpret_cast<const unsigned*>(verified+off)==1;};
                                const auto scene=unsigned(on(0x63b45c)) | (unsigned(on(0x63b394))<<1) | fields;
                                const unsigned reject=transition.Reject(GetTickCount64(),scene,on(0x427cb0));
                                lighting[105]=EnbIndirectWeight(verified);
                                lighting[107]=float(fields | Features75(verified,true,false,false,false) | (reject<<17));
                                static thread_local bool seenFields{};
                                if(!seenFields){History99::Trace("fields",fields,0);seenFields=true;}
                            }
                        }
                        History99::Bind(raw.Get(),verified,views,lighting,maps.enbFilter);
                    }
                    const auto environmentFormat = environmentView.Format;
                    auto* baseView = views[0] ? views[0].Get() : originalViews[0];
                    const auto effectiveBaseFormat = ViewDescription(baseView).Format;
                    const char* baseDecode = LinearFormat(effectiveBaseFormat) != effectiveBaseFormat ?
                        "硬件 sRGB" : "沿用纹理格式";
                    if (lighting[55] == 1.f) {
                        if (LinearFormat(effectiveBaseFormat) == effectiveBaseFormat) baseDecode = "材质指定线性";
                        else {
                            auto linear = NamedMaskView(device, context, baseView);
                            if (linear) {
                                views[0] = std::move(linear);
                                flags |= liveDiffuse;
                                baseDecode = "材质指定线性视图";
                            }
                        }
                    } else if (NeedsSrgbDecode(effectiveBaseFormat) ||
                               (lighting[55] == 2.f && baseView && LinearFormat(effectiveBaseFormat) == effectiveBaseFormat)) {
                        auto srgb = ForceManualBaseSrgb() ? ComPtr<ID3D11ShaderResourceView>{} : SrgbColorView(device, baseView);
                        if (srgb) {
                            views[0] = std::move(srgb);
                            flags |= liveDiffuse;
                            baseDecode = "硬件 sRGB";
                        } else {
                            flags |= decodeBase;
                            baseDecode = "着色器 sRGB";
                        }
                    }
                    if (SeparateVertexOcclusion()) flags |= separateVertexOcclusion;
                    const auto debugView = MaterialDebugView();
                    flags |= (debugView & 15u) << debugViewShift;
                    const auto outputPolicy = SceneOutputPolicy();
                    if (outputPolicy == 2 || (outputPolicy == 0 && NeedsSrgbDecode(baseFormat)))
                        flags |= encodeSceneColor;
                    if (NeedsSrgbDecode(environmentFormat)) flags |= decodeEnvironment;
                    if (LinearFormat(environmentFormat) != environmentFormat) flags |= legacyEnvironment;
                    if (environmentView.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE &&
                        environmentView.TextureCube.MipLevels > 1 &&
                        environmentFormat == DXGI_FORMAT_R16G16B16A16_FLOAT &&
                        EndsWithAscii(environmentPath, "_ibl.dds")) flags |= diffuseProbe;
                    // Skyrim may bind a default cube or no SRV for an absent asset.
                    if (environmentView.ViewDimension != D3D11_SRV_DIMENSION_TEXTURECUBE ||
                        (!views[2] && SameTexturePath(paths[2], "BSShader_DefCubeMap"))) flags |= useSceneEnvironment;
                    if (((flags & useSceneEnvironment) != 0 || !IsHdrEnvironment(environmentFormat)) &&
                        std::none_of(maps.roomReflection.begin(),maps.roomReflection.end(),[](auto s){return !s.empty();})) lighting[63]=0.f;
                    if (debugView > 15) lighting[47] = static_cast<float>(debugView);
                    const bool explicitDiffuse = lighting[48] > 0.f;
                    const float diffuseWeight = explicitDiffuse ? lighting[48] - 1.f :
                        (lighting[39] > 0.f ? lighting[39] - 1.f : scale);
                    if (!MaterialPreviewBypassed()) {
                        flags |= extendedSurface;
                        const auto normalFormat = ViewDescription(views[1] ? views[1].Get() : originalViews[1]).Format;
                        if (normalFormat == DXGI_FORMAT_BC5_UNORM) lighting[50] = 1.f;
                        if (normalFormat == DXGI_FORMAT_BC5_SNORM) lighting[50] = 2.f;
                    }
                    const float probeScale = lighting[39] > 0.f ? lighting[39] - 1.f : scale;
                    pbr = {scale, probeScale, lighting[39] > 0.f, (flags & encodeSceneColor) != 0, baseDecode,
                        maps.inheritedEffects, maps.overriddenEffects, 0};
                    if (!enbActive && diffuseWeight > 0.0f && (flags & (useSceneEnvironment | diffuseProbe)) == 0 &&
                        ((flags & (decodeEnvironment | legacyEnvironment)) != 0 ||
                            IsHdrEnvironment(environmentFormat))) {
                        views[irradianceIndex] = GetDiffuseIrradiance(context, device, environment,
                            (flags & decodeEnvironment) != 0);
                        if (views[irradianceIndex]) flags |= legacyDiffuseProbe;
                    }
                    if (layout == MaskLayout::mro &&
                        EndsWithAscii(PackedStem(maskPath), "_height_mro") && !MaterialPreviewBypassed())
                        flags |= heightMask;
                    const auto bindMap = [&](std::string_view path, UINT index, MaterialFlag flag, TextureColorSpace colorSpace) {
                        if (path.empty()) return;
                        bool mounted = false;
                        views[index] = ReloadTexture(device, path, DXGI_FORMAT_UNKNOWN, colorSpace, false, true, &mounted);
                        if (views[index]) flags |= flag;
                    };
                    bindMap(maps.fuzz, fuzzTextureIndex, fuzzTexture, TextureColorSpace::srgb);
                    bindMap(maps.coatColor, coatColorIndex, coatColorTexture, TextureColorSpace::srgb);
                    bindMap(maps.coatNormal, coatNormalIndex, coatNormalTexture, TextureColorSpace::linear);
                    if (maps.deriveFuzzWeight && !views[fuzzTextureIndex]) lighting[12] = 0.f;
                    if (maps.deriveCoatWeight && !views[coatColorIndex] && !views[coatNormalIndex]) lighting[18] = 0.f;
                    if (!maps.bentNormal.empty()) {
                        views[bentNormalIndex] = ReloadTexture(device, maps.bentNormal, DXGI_FORMAT_UNKNOWN,
                            TextureColorSpace::linear, false, true);
                        const auto format = ViewDescription(views[bentNormalIndex].Get()).Format;
                        if (format == DXGI_FORMAT_BC5_SNORM || format == DXGI_FORMAT_R8G8_SNORM ||
                            format == DXGI_FORMAT_R16G16_SNORM) views[bentNormalIndex].Reset();
                        lighting[52] = views[bentNormalIndex] ? 1.f : 0.f;
                        if (!views[bentNormalIndex]) pbr.missingMaps |= 8u;
                    }
                    if ((lighting[53] > 0.f || lighting[62] > 0.f) && !maps.sky.empty()) {
                        views[skyIndex] = ReloadTexture(device, maps.sky, DXGI_FORMAT_UNKNOWN,
                            TextureColorSpace::linear, true, true);
                        const auto skyView = ViewDescription(views[skyIndex].Get());
                        if (skyView.ViewDimension != D3D11_SRV_DIMENSION_TEXTURECUBE || !IsHdrEnvironment(skyView.Format))
                            views[skyIndex].Reset();
                        if (!views[skyIndex] || skyView.TextureCube.MipLevels < 2) lighting[62] = 0.f;
                    }
                    if (!views[skyIndex]) lighting[53] = lighting[62] = 0.f;
                    if (WantsRoomCubemapBindings(lighting)) {
                        unsigned roomMask = 0, roomMipBits = 0;
                        for (UINT i = 0; i < maps.roomReflection.size(); ++i) {
                            if (maps.roomReflection[i].empty()) continue;
                            pbr.roomRequested |= 1u << i;
                            UINT lastMip = 0;
                            auto view = ResolveRoomMap(device, i, maps.roomReflection[i], &lastMip);
                            if (!view) continue;
                            views[firstRoomReflectionIndex + i] = std::move(view);
                            roomMask |= 1u << i;
                            roomMipBits |= lastMip << (4u + i * 5u);
                        }
                        pbr.roomBound = roomMask;
                        if(!roomMask && (enbActive || (flags & useSceneEnvironment) || !IsHdrEnvironment(environmentFormat)))lighting[63]=0.f;
                        // 4 occupancy bits + 4*5 mip bits fit exactly in a float integer.
                        lighting[97] = static_cast<float>(roomMask | roomMipBits);
                    }
                    if (!maps.fuzz.empty() && !views[fuzzTextureIndex]) pbr.missingMaps |= 1u;
                    if (!maps.coatColor.empty() && !views[coatColorIndex]) pbr.missingMaps |= 2u;
                    if (!maps.coatNormal.empty() && !views[coatNormalIndex]) pbr.missingMaps |= 4u;
                    if (maps.emissiveStrength > 0.f) {
                        auto emissivePath = maps.emissive;
                        if (emissivePath.empty() && maps.useNifEmissive) {
                            // NativePBR uses slot 2 on its Environment Map materials.
                            // No vanilla Glow Map flag is required on this path.
                            emissivePath = edited ? std::string_view(edited->emissivePath) : textureSetPath(2);
                        }
                        bool mountedResource = false;
                        views[emissiveIndex] = ReloadTexture(device, emissivePath, DXGI_FORMAT_UNKNOWN,
                            TextureColorSpace::srgb, false, true, &mountedResource);
                        if (views[emissiveIndex]) {
                            flags |= emissiveTexture;
                            lighting[37] = maps.emissiveStrength;
                            if (mountedResource)
                                emissionStatus = maps.emissive.empty() ? "自发光使用游戏资源中的 NIF 槽 2" : "自发光使用游戏资源中的覆盖贴图";
                            else
                                emissionStatus = maps.emissive.empty() ? "自发光使用 NIF 槽 2 的松散 DDS" : "自发光使用松散覆盖贴图";
                        } else if (!emissivePath.empty()) {
                            emissionStatus = "自发光 DDS 尚未加载或无法读取，沿用原材质发光";
                        }
                    }
                    const bool wantsProbeSpecular = probeScale > 0.f && lighting[1] > 0.f && lighting[16] > 0.f;
                    const bool wantsSkyOcclusion = lighting[60] > 0.f &&
                        (lighting[53] > 0.f || (lighting[62] > 0.f && lighting[67] == 0.f));
                    if (lighting[15] > 0.f || wantsProbeSpecular || wantsSkyOcclusion) {
                        if (DynamicProbeRequested())
                            ObserveDynamicProbeDraw(context, reinterpret_cast<const void*>(gameBase + rendererRva));
                        float opacity = 0.f;
                        ID3D11ShaderResourceView* hitDistance = nullptr;
                        views[dynamicProbeIndex] = DynamicProbeView(context, opacity, wantsSkyOcclusion ? &hitDistance : nullptr);
                        views[probeDistanceIndex] = hitDistance;
                        lighting[60] = hitDistance ? lighting[60] * opacity : 0.f;
                        if (views[dynamicProbeIndex] && (lighting[15] > 0.f || wantsProbeSpecular)) {
                            flags |= dynamicProbe;
                            if (opacity < 1.f) {
                                flags |= probeTransition;
                                lighting[36] = opacity;
                            }
                        }
                    }
                    if (!views[probeDistanceIndex]) lighting[60] = 0.f;
                    static const bool qa99=GetEnvironmentVariableW(L"NATIVEPBR_QA_HYBRID99",nullptr,0)!=0;
                    if(qa99){
                        const unsigned route=(enbActive?1u:0u)|(views[dynamicProbeIndex]?2u:0u)|(pbr.roomBound?4u:0u)|(views[ggxIndex]?8u:0u);
                        static thread_local unsigned observedRoutes{};
                        if(!(observedRoutes&(1u<<route))){
                            observedRoutes|=1u<<route;
                            History99::Trace("cubeNativeRoomGGX",route,pbr.roomBound);
                        }
                    }
                    if (probeScale <= 0.f || lighting[1] <= 0.f)
                        reflectionStatus = "静态与动态镜面反射倍率已关闭";
                    else if ((flags & dynamicProbe) != 0 && wantsProbeSpecular)
                        reflectionStatus = "镜面可混合动态探针，方向缺失时走静态回退";
                    else if (enbActive) reflectionStatus = "ENB 动态立方图（线性 HDR）";
                    else if ((flags & useSceneEnvironment) != 0)
                        reflectionStatus = DynamicProbeRequested() && wantsProbeSpecular ?
                            "缺少 cubemap，动态探针未就绪，使用场景环境光" : "缺少 cubemap，使用场景环境光";
                    else
                        reflectionStatus = DynamicProbeRequested() && wantsProbeSpecular ?
                            "动态探针未就绪，使用静态 cubemap" : "使用静态 cubemap";
                } else {
                    reflectionStatus = "已命名的 PBR 遮罩无法绑定";
                    layout = MaskLayout::none;
                    if (!reportedViewFailure.exchange(true)) {
                        logMessage("NativePBR: could not bind a named material; leaving the existing shader data in place.\n");
                    }
                }
            }

            if (layout == MaskLayout::none) {
                if (!flags) {
                    if (*reflectionStatus) ObserveMaterialDiagnostic(maskPath, diffusePath, environmentPath,
                        record ? Field<std::uint32_t>(record, 0) : 0, "未绑定 PBR", scale, 0.f, reflectionStatus);
                    return;
                }
                lighting = GetLightingValues({});
            }
            const bool advanced = (flags & (heightMask | emissiveTexture)) != 0 || lighting[10] > 0.f ||
                lighting[11] > 0.f || lighting[12] > 0.f || lighting[13] > 0.f ||
                lighting[18] > 0.f || lighting[26] != 0.f || lighting[28] > 0.f || lighting[38] != 0.f || lighting[52] > 0.f;
            bool usesBasic = false;
            if (layout != MaskLayout::none && !advanced) {
                drawShader = ShaderForTechnique(device, technique, ShaderVariant::basic);
                usesBasic = drawShader != nullptr;
            }
            if (layout != MaskLayout::none && !drawShader) {
                const bool waterFilm = lighting[10] > 0.f && lighting[54] > 0.f;
                if (!waterFilm) drawShader = ShaderForTechnique(device, technique, ShaderVariant::dry);
                if (!ours && !drawShader) drawShader = ShaderForTechnique(device, technique);
            }
            if (!ours && !drawShader) {
                ObserveMaterialDiagnostic(maskPath, diffusePath, environmentPath,
                    technique, "沿用游戏着色器", originalScale, 0.f,
                    *reflectionStatus && layout == MaskLayout::none ? reflectionStatus : "无法创建兼容的替换着色器");
                return;
            }
            if (drawShader == previousShader.Get()) drawShader = nullptr;
            if (drawShader) {
                // Preserve external shaders that use D3D11 dynamic linkage.
                std::array<ID3D11ClassInstance*, D3D11_SHADER_MAX_INTERFACES> classes{};
                UINT classCount = static_cast<UINT>(classes.size());
                ComPtr<ID3D11PixelShader> current;
                context->PSGetShader(&current, classes.data(), &classCount);
                for (UINT index = 0; index < std::min(classCount, static_cast<UINT>(classes.size())); ++index)
                    if (classes[index]) classes[index]->Release();
                if (classCount != 0 || current.Get() != previousShader.Get()) return;
            }
            bool lampLights = false, screenOnly=false;
            if (layout != MaskLayout::none && lamplighterRoute && HasLampLightContract(previousShader.Get(), technique, &screenOnly)) {
                ComPtr<ID3D11Buffer> provider;
                context->PSGetConstantBuffers(13, 1, &provider);
                D3D11_BUFFER_DESC desc{};
                if (provider) provider->GetDesc(&desc);
                lampLights = desc.ByteWidth == 348 * 16;
            }
            if (!lampLights && expandedMeshLights && MeshLightsReady93(context)) {
                sceneBits |= 2048u;
                static thread_local bool reportedMeshLights{};
                if (!std::exchange(reportedMeshLights,true) && logMessage)
                    logMessage("NativePBR Mesh93: verified 1.6.0 and 1696-byte b2; count validated in PS.\n");
            }
            if (traceThisMaterial) {
                traceLampLights = lampLights;
                traceScreen90=screenOnly;
                traceHistory90=(static_cast<unsigned>(lighting[107])>>17)&127u;
                static thread_local unsigned contractSamples{};
                if (contractSamples++ < 4) {
                    char line[180]{};
                    std::snprintf(line,sizeof(line),"Lamp64 setup: tech=%08x route=%d contract=%d bufferReady=%d\n",
                        technique,lamplighterRoute,HasLampLightContract(previousShader.Get(),technique),lampLights);
                    logMessage(line);
                }
            }
            const MaterialState state{layoutMagic, static_cast<std::uint32_t>(layout) | (layout != MaskLayout::none ? sceneBits : 0u) | (lampLights ? (screenOnly ? 768u : 256u) : 0u),
                flags, std::bit_cast<std::uint32_t>(scale)};
            // Drop optional fields before retrying the 0.75 and 0.69 paths.
            while (!BindMaterialState(context, device, state, views, lighting)) {
                if (views[23]) {
                    views[23].Reset();views[24].Reset();views[25].Reset();lighting[109]=lighting[110]=0;
                } else if (views[ambientIndex] || views[enbSkyIndex] || views[iblIndex]) {
                    views[ambientIndex].Reset();
                    views[enbSkyIndex].Reset();
                    views[iblIndex].Reset();
                    lighting[107]=float(static_cast<unsigned>(lighting[107]) & 16383u);
                } else if (views[ggxIndex]) {
                    views[ggxIndex].Reset();
                    lighting[106] = 1.f;
                } else if (views[historyIndex]) {
                    views[historyIndex].Reset();
                    lighting[104] = 0.f;
                } else return;
            }
            if (!maskPath.empty() || !diffusePath.empty()) {
                const char* variant = layout == MaskLayout::none ? "普通环境遮罩" : usesBasic ? "基础 PBR" : "高级 PBR";
                const float weight = (flags & dynamicProbe) == 0 ? 0.f : (flags & probeTransition) != 0 ? lighting[36] : 1.f;
                ObserveMaterialDiagnostic(maskPath, diffusePath, environmentPath,
                    record ? Field<std::uint32_t>(record, 0) : 0, variant, originalScale, weight, reflectionStatus,
                    emissionStatus, layout != MaskLayout::none ? &pbr : nullptr);
            }
            if (traceMaterial[0] && paths[3].find(traceMaterial) != std::string_view::npos) {
                static thread_local LightingValues lastLighting{};
                if (lastLighting != lighting) {
                    lastLighting = lighting;
                    char trace[512]{};
                    std::snprintf(trace, sizeof(trace), "NativePBR tuning: ev=%.3f env=%.3f fill=%.3f bounce=%.3f rough=%.3f wet=%.3f flow=%.3f fuzz=%.3f glint=%.3f coat=%.3f coatRough=%.3f scatter=%.3f indirect=%.3f drops=%.3f puddles=%.3f shelter=%.3f probeEV=%.3f height=%d fuzzMap=%d coatColor=%d coatNormal=%d variant=%s probeBlend=%.3f\n",
                        static_cast<double>(lighting[0]), static_cast<double>(lighting[1]), static_cast<double>(lighting[2]),
                        static_cast<double>(lighting[3]), static_cast<double>(lighting[4]),
                        static_cast<double>(lighting[10]), static_cast<double>(lighting[11]),
                        static_cast<double>(lighting[12]), static_cast<double>(lighting[13]),
                        static_cast<double>(lighting[18]), static_cast<double>(lighting[19]),
                        static_cast<double>(lighting[26]), static_cast<double>(lighting[27]),
                        static_cast<double>(lighting[28]), static_cast<double>(lighting[29]),
                        static_cast<double>(lighting[30]), static_cast<double>(lighting[31]),
                        (flags & heightMask) != 0, (flags & fuzzTexture) != 0,
                        (flags & coatColorTexture) != 0, (flags & coatNormalTexture) != 0, usesBasic ? "basic" : "advanced",
                        (flags & dynamicProbe) == 0 ? 0.0 :
                            (flags & probeTransition) != 0 ? static_cast<double>(lighting[36]) : 1.0);
                    logMessage(trace);
                }
            }
            if (drawShader) {
                binding.previousShader = std::move(previousShader);
                binding.installedShader = drawShader;
                context->PSSetShader(drawShader, nullptr, 0);
                if (lamplighterRoute) {
                    ComPtr<ID3D11PixelShader> actual;
                    context->PSGetShader(&actual, nullptr, nullptr);
                    if (actual.Get() != drawShader) {
                        RestoreNamedMask();
                        ObserveMaterialDiagnostic(maskPath, diffusePath, environmentPath, technique,
                            "沿用外部着色器", scale, 0.f, "绑定后外部渲染器再次替换了像素着色器");
                        return;
                    }
                }
                binding.lamplighterRoute = lamplighterRoute;
                if (lamplighterRoute) {
                    static thread_local bool reportedToMenu{};
                    if (!std::exchange(reportedToMenu, true)) SetLamplighterRouteStatus(RouteStatus::bound);
                }
                if (lamplighterRoute && traceMaterial[0] && maskPath.find(traceMaterial) != std::string_view::npos) {
                    static thread_local bool reportedRoute{};
                    if (!std::exchange(reportedRoute, true)) logMessage("NativePBR Route57: named draw bound a PBR shader.\n");
                }
            }
            TraceMaterialState(material, paths[3].empty() ? paths[0] : paths[3], state, views);
            if (layout != MaskLayout::none) {
                auto& reported = layout == MaskLayout::rmaos ? reportedRmaos :
                    layout == MaskLayout::orm ? reportedOrm : reportedMro;
                if (!reported.exchange(true)) {
                    logMessage(layout == MaskLayout::rmaos ? "NativePBR: activated named RMAOS material.\n" :
                        layout == MaskLayout::orm ? "NativePBR: activated named ORM material.\n" :
                        "NativePBR: activated named MRO material.\n");
                }
            }
        }


        void RestoreMaterial(void* shader, const void* material)
        {
            traceThisMaterial = false;
            RestoreNamedMask();
            originalRestore(shader, material);
        }

        void RestoreTechnique(void* shader, std::uint32_t technique)
        {
            traceThisMaterial = false;
            RestoreNamedMask();
            originalTechniqueRestore(shader, technique);
        }
    }

    MaskLayout MaskLayoutFromPath(std::string_view path)
    {
        path = PackedStem(path);
        if (EndsWithAscii(path, "_mro")) return MaskLayout::mro;
        if (EndsWithAscii(path, "_orm")) return MaskLayout::orm;
        if (EndsWithAscii(path, "_rmaos")) return MaskLayout::rmaos;
        return MaskLayout::none;
    }

    bool BindNamedMask(ID3D11DeviceContext* context, ID3D11ShaderResourceView* view,
        MaskLayout layout, bool decodeBaseSrgb, ID3D11ShaderResourceView* irradiance)
    {
        if (!context || !view || layout == MaskLayout::none) return false;
        auto* device = DeviceForContext(context);
        if (!device) return false;
        ShaderViews views{};
        views[3] = NamedMaskView(device, context, view);
        views[irradianceIndex] = irradiance;
        const auto flags = (decodeBaseSrgb ? decodeBase : 0u) | (irradiance ? legacyDiffuseProbe : 0u);
        return views[3] && BindMaterialState(context, device,
            {layoutMagic, static_cast<std::uint32_t>(layout), flags, 0}, views, {0.f, 1.f, 0.f, 1.f, 0.f, 1.f, 1.f, 1.f});
    }

    void RestoreNamedMask()
    {
        if (!binding.context) return;
        if (binding.installedShader) {
            ComPtr<ID3D11PixelShader> current;
            binding.context->PSGetShader(&current, nullptr, nullptr);
            if (current.Get() == binding.installedShader) {
                binding.context->PSSetShader(binding.previousShader.Get(), nullptr, 0);
                if (binding.lamplighterRoute && traceMaterial[0]) {
                    static thread_local bool reportedRestore{};
                    if (!std::exchange(reportedRestore, true)) logMessage("NativePBR Route57: restored the prior Lamplighter shader.\n");
                }
            }
            binding.installedShader = nullptr;
            binding.lamplighterRoute = false;
            binding.previousShader.Reset();
        }
        unsigned restoreSlots = 0;
        ForEachSlotRange(binding.resourceSlots, [&](UINT first, UINT count) {
            ResourceSlots current;
            binding.context->PSGetShaderResources(firstResourceSlot + first, count, current.data());
            for (UINT offset = 0; offset < count; ++offset) {
                const UINT index = first + offset;
                // Preserve bindings replaced by ENB after SetupMaterial.
                if (current[offset] == binding.installedResources[index].Get() &&
                    current[offset] != binding.previousResources[index].Get()) restoreSlots |= 1u << index;
                if (current[offset]) current[offset]->Release();
            }
        });
        ForEachSlotRange(restoreSlots, [&](UINT first, UINT count) {
            ResourceSlots previous;
            for (UINT offset = 0; offset < count; ++offset) {
                previous[offset] = binding.previousResources[first + offset].Get();
            }
            binding.context->PSSetShaderResources(firstResourceSlot + first, count, previous.data());
        });
        binding.previousResources = {};
        binding.installedResources = {};
        binding.resourceSlots = 0;
        binding.context.Reset();
    }


    void TagReplacementShader(ID3D11PixelShader* shader)
    {
        shader->SetPrivateData(shaderTag, sizeof(layoutMagic), &layoutMagic);
    }

    bool MaterialTraceEnabled()
    {
        return traceMaterial[0] != '\0';
    }

    void TagOriginalShaderId(ID3D11PixelShader* shader, const unsigned char* id)
    {
        shader->SetPrivateData(shaderIdTag, 16, id);
    }

    bool OriginalShaderIdMatches(ID3D11PixelShader* shader, const unsigned char* expected)
    {
        std::array<unsigned char, 16> id{};
        UINT size = static_cast<UINT>(id.size());
        return shader && SUCCEEDED(shader->GetPrivateData(shaderIdTag, &size, id.data())) &&
            size == id.size() && std::equal(id.begin(), id.end(), expected);
    }

    bool InstallMaterialHooks(LogFunction log, PatchFunction patch)
    {
        patchDrawSlot = patch;
        const DWORD traceLength = GetEnvironmentVariableA("NATIVEPBR_TRACE_MATERIAL", traceMaterial, sizeof(traceMaterial));
        char bridgeFlag[2]{};
        traceLightBindings = GetEnvironmentVariableA("NATIVEPBR_LIGHT_BRIDGE_TRACE", bridgeFlag, sizeof(bridgeFlag)) == 1 && bridgeFlag[0] == '1';
        if (traceLength >= sizeof(traceMaterial)) traceMaterial[0] = '\0';
        gameBase = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(gameBase);
        if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(gameBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.TimeDateStamp != 0x5dcae282 ||
            nt->OptionalHeader.SizeOfImage <= rendererRva + rendererContextOffset + sizeof(void*)) {
            log("NativePBR: material hooks skipped because the EXE layout does not match 1.5.97.\n");
            return false;
        }
        auto** table = reinterpret_cast<void**>(gameBase + lightingTableRva);
        auto* setup = table[setupMaterialSlot];
        auto* restore = table[restoreMaterialSlot];
        auto* technique = table[restoreTechniqueSlot];
        auto* setupHook = reinterpret_cast<void*>(&SetupMaterial);
        auto* restoreHook = reinterpret_cast<void*>(&RestoreMaterial);
        auto* techniqueHook = reinterpret_cast<void*>(&RestoreTechnique);
        if (setup == setupHook && restore == restoreHook && technique == techniqueHook) return true;

        // The verified game vtable defines the calling convention, including for existing mod hooks.
        const auto isCallable = [](const void* callback) {
            MEMORY_BASIC_INFORMATION info{};
            if (!callback || !VirtualQuery(callback, &info, sizeof(info)) || info.State != MEM_COMMIT ||
                (info.Protect & PAGE_GUARD)) {
                return false;
            }
            constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                PAGE_EXECUTE_WRITECOPY;
            return (info.Protect & executable) != 0;
        };
        if (setup == setupHook || restore == restoreHook || technique == techniqueHook ||
            !isCallable(setup) || !isCallable(restore) || !isCallable(technique)) {
            log("NativePBR: material hooks skipped because a lighting callback could not be chained.\n");
            return false;
        }
        originalSetup = reinterpret_cast<MaterialCall>(setup);
        originalRestore = reinterpret_cast<MaterialCall>(restore);
        originalTechniqueRestore = reinterpret_cast<TechniqueCall>(technique);
        logMessage = log;

        // Install cleanup callbacks first. Setup remains untouched if either fails.
        if (patch(&table[restoreMaterialSlot], restore, restoreHook)) {
            if (patch(&table[restoreTechniqueSlot], technique, techniqueHook)) {
                if (patch(&table[setupMaterialSlot], setup, setupHook)) {
                    const auto reportChain = [log](const char* label, void* target, std::uintptr_t vanilla) {
                        if (reinterpret_cast<std::uintptr_t>(target) == vanilla) return;
                        HMODULE owner = nullptr;
                        wchar_t path[32768];
                        char name[256] = "<executable trampoline>";
                        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(target), &owner)) {
                            const DWORD length = GetModuleFileNameW(owner, path, ARRAYSIZE(path));
                            if (length && length < ARRAYSIZE(path)) {
                                const std::wstring_view fullName(path, length);
                                const auto separator = fullName.find_last_of(L"/\\");
                                const wchar_t* baseName = separator == fullName.npos ? path : path + separator + 1;
                                if (!WideCharToMultiByte(CP_UTF8, 0, baseName, -1, name, sizeof(name), nullptr, nullptr))
                                    name[0] = '\0';
                            }
                        }
                        char message[384];
                        std::snprintf(message, sizeof(message), "NativePBR: chaining %s from %s (RVA %llx).\n",
                            label, name[0] ? name : "<unknown module>", owner ? static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(target)-reinterpret_cast<std::uintptr_t>(owner)) : 0ull);
                        log(message);
                    };
                    reportChain("SetupMaterial", setup, gameBase + setupMaterialRva);
                    reportChain("RestoreMaterial", restore, gameBase + restoreMaterialRva);
                    reportChain("RestoreTechnique", technique, gameBase + restoreTechniqueRva);
                    log("NativePBR: attached to Skyrim lighting materials by filename.\n");
                    return true;
                }
                patch(&table[restoreTechniqueSlot], techniqueHook, technique);
            }
            patch(&table[restoreMaterialSlot], restoreHook, restore);
        }
        log("NativePBR: material hook installation did not complete.\n");
        return false;
    }
}

