#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wrl/client.h>

#include "MaterialBinding.h"
#include "DiffuseIrradiance.h"
#include "DynamicProbe.h"
#include "LightingSettings.h"
#include "NifMaterialReload.h"
#include "TextureReload.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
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
        constexpr std::array<UINT, 9> textureSlots{123, 124, 125, 126, 120, 119, 118, 117, 116};
        constexpr UINT dynamicProbeIndex = 4;
        constexpr UINT rainClockIndex = 5;
        constexpr UINT fuzzTextureIndex = 6;
        constexpr UINT coatColorIndex = 7;
        constexpr UINT coatNormalIndex = 8;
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
            coatExtension = 1048576, coatColorTexture = 2097152, coatNormalTexture = 4194304, probeTransition = 8388608
        };
        constexpr GUID shaderTag{0x6e288145, 0xbb86, 0x4e96, {0x97,0x29,0x93,0xc2,0xf1,0x5c,0x91,0x74}};
        constexpr GUID shaderIdTag{0x732e9c79, 0x102d, 0x4c20, {0xb3,0x4e,0xb5,0x38,0x42,0x11,0x90,0xb1}};
        constexpr GUID linearViewTag{0x8cabbad4, 0x6afc, 0x46d4, {0xbb,0x17,0x32,0x77,0xb7,0x68,0xe5,0x9a}};

        // Skyrim SE 1.5.97. Address Library IDs 305261, 304555, 524907, 524773.
        constexpr std::uintptr_t lightingTableRva = 0x1864de8;
        constexpr std::uintptr_t envmapMaterialTableRva = 0x185dc40;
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
        };

        struct Binding
        {
            ComPtr<ID3D11Device> device;
            ComPtr<ID3D11DeviceContext> deviceContext;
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
            // Animation time varies independently of the immutable material-state cache.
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

        ID3D11Device* DeviceForContext(ID3D11DeviceContext* context)
        {
            if (binding.deviceContext.Get() != context) {
                ComPtr<ID3D11Device> device;
                context->GetDevice(&device);
                if (!device) return nullptr;
                if (binding.device.Get() != device.Get()) {
                    binding.configurations = {};
                    binding.nextConfiguration = 0;
                    binding.lastConfiguration = nullptr;
                    binding.rainClockBuffer.Reset();
                    binding.rainClockView.Reset();
                    binding.device = std::move(device);
                }
                binding.deviceContext = context;
            }
            return binding.device.Get();
        }

        bool BindMaterialState(ID3D11DeviceContext* context, ID3D11Device* device,
            MaterialState state, ShaderViews views, LightingValues lighting)
        {
            RestoreNamedMask();
            if (state[1] != 0) {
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
                const std::array data{state, std::bit_cast<MaterialState>(std::array{
                    lighting[0], lighting[1], lighting[2], lighting[3]}),
                    std::bit_cast<MaterialState>(std::array{lighting[4], lighting[5], lighting[6], lighting[7]}),
                    std::bit_cast<MaterialState>(std::array{lighting[8], 1.f - lighting[9], lighting[10], lighting[11]}),
                    std::bit_cast<MaterialState>(std::array{lighting[12], lighting[13], lighting[14], lighting[15]}),
                    std::bit_cast<MaterialState>(std::array{lighting[16], lighting[17], lighting[18], lighting[19]}),
                    std::bit_cast<MaterialState>(std::array{lighting[20], lighting[21], lighting[22], lighting[23]}),
                    std::bit_cast<MaterialState>(std::array{lighting[24], lighting[25], lighting[26], lighting[27]}),
                    std::bit_cast<MaterialState>(std::array{lighting[28], lighting[29], lighting[30], lighting[31]}),
                    std::bit_cast<MaterialState>(std::array{lighting[32], lighting[33], lighting[34], lighting[35]}),
                    std::bit_cast<MaterialState>(std::array{lighting[36], 0.f, 0.f, 0.f})};
                desc.ByteWidth = static_cast<UINT>(sizeof(data));
                desc.Usage = D3D11_USAGE_IMMUTABLE;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                const D3D11_SUBRESOURCE_DATA initial{data.data(), 0, 0};
                ComPtr<ID3D11Buffer> buffer;
                if (FAILED(device->CreateBuffer(&desc, &initial, &buffer))) return false;
                D3D11_SHADER_RESOURCE_VIEW_DESC layout{};
                layout.Format = DXGI_FORMAT_R32G32B32A32_UINT;
                layout.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
                layout.Buffer.NumElements = static_cast<UINT>(data.size());
                ShaderView view;
                if (FAILED(device->CreateShaderResourceView(buffer.Get(), &layout, &view))) return false;
                *configuration = {state, lighting, std::move(view)};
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
            ForEachSlotRange(binding.resourceSlots, [&](UINT first, UINT count) {
                ResourceSlots previous, installed;
                context->PSGetShaderResources(firstResourceSlot + first, count, previous.data());
                for (UINT offset = 0; offset < count; ++offset) {
                    binding.previousResources[first + offset].Attach(previous[offset]);
                    installed[offset] = binding.installedResources[first + offset].Get();
                }
                context->PSSetShaderResources(firstResourceSlot + first, count, installed.data());
            });
            return true;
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
            ShaderView last;
            UINT size = sizeof(ID3D11ShaderResourceView*);
            if (SUCCEEDED(original->GetPrivateData(liveCopyTag, &size, last.GetAddressOf())) &&
                last.Get() == updated) return true;
            ComPtr<ID3D11Resource> destinationResource, sourceResource;
            original->GetResource(&destinationResource);
            updated->GetResource(&sourceResource);
            ComPtr<ID3D11Texture2D> destination, source;
            if (!destinationResource || !sourceResource ||
                FAILED(destinationResource.As(&destination)) || FAILED(sourceResource.As(&source))) return false;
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
            if (!reported.insert(std::string(name) + "|" + identifier).second) return;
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

        void SetupMaterial(void* shader, const void* material)
        {
            RestoreNamedMask();
            originalSetup(shader, material);
            if (!material || Field<std::uintptr_t>(material, 0) != gameBase + envmapMaterialTableRva) return;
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
            const NifMaterial* edited = nullptr;
            if (HasNifMaterialOverrides()) {
                edited = FindReloadedNifMaterial(paths, originalScale);
                if (!edited) {
                    // The engine can bind a default resource for an empty NIF slot.
                    // Read the material's texture-set paths before comparing edits.
                    const auto set = Field<const void*>(material, 0x78);
                    if (set) {
                        using GetPath = const char* (*)(const void*, unsigned);
                        const auto getPath = Field<GetPath*>(set, 0)[0x25];
                        constexpr unsigned slots[]{0, 1, 4, 5};
                        for (unsigned i = 0; i < 4; ++i) {
                            const char* name = getPath(set, slots[i]);
                            sourcePaths[i] = name ? name : "";
                        }
                        edited = FindReloadedNifMaterial(sourcePaths, originalScale);
                    }
                }
            }
            LightingValues lighting{};
            const bool tuningOnly = layout == MaskLayout::none && !edited;
            if (tuningOnly) {
                lighting = GetLightingValues({});
                if (!HasLightingAdjustment(lighting, false)) return;
            }
            const auto record = ActiveShaderRecord();
            auto* activeShader = record ? Field<ID3D11PixelShader*>(record, shaderInterfaceOffset) : nullptr;
            auto* context = Field<ID3D11DeviceContext*>(reinterpret_cast<const void*>(gameBase + rendererRva),
                rendererContextOffset);
            if (!context) return;
            ID3D11PixelShader* drawShader = nullptr;
            ComPtr<ID3D11PixelShader> previousShader;
            const bool ours = ShaderIsOurs(activeShader);
            if (tuningOnly && !ours) return;
            auto* device = DeviceForContext(context);
            if (!device) return;
            if (tuningOnly) {
                BindMaterialState(context, device, {layoutMagic, 0, 0, 0}, {}, lighting);
                return;
            }
            if (activeShader && !ours) {
                context->PSGetShader(&previousShader, nullptr, nullptr);
                if (previousShader.Get() == activeShader) {
                    drawShader = ShaderForTechnique(device, Field<std::uint32_t>(record, 0));
                }
            }
            const bool replacement = drawShader || ours;
            if (MaterialTraceEnabled() && !paths[3].empty()) {
                TraceMaterial(paths[3].data(), drawShader ? drawShader : activeShader, replacement);
            }

            constexpr std::array<std::uint32_t, 4> textureFlags{liveDiffuse, liveNormal, liveEnvironment, liveMask};
            ShaderViews views{};
            std::uint32_t flags = 0;
            auto environmentPath = paths[2];
            auto maskPath = paths[3];
            for (std::size_t index = 0; index < offsets.size(); ++index) {
                const bool changedPath = replacement && edited && !SameTexturePath(edited->paths[index], sourcePaths[index]);
                const std::string_view selected = changedPath ? std::string_view(edited->paths[index]) : paths[index];
                const bool dataTexture = replacement &&
                    (index == 1 || (index == 3 && MaskLayoutFromPath(selected) != MaskLayout::none));
                if (selected.empty()) continue;
                views[index] = ReloadTexture(device, selected, ViewDescription(originalViews[index]).Format,
                    dataTexture ? TextureColorSpace::linear : TextureColorSpace::preserve, index == 2, changedPath);
                if (views[index]) {
                    if (!replacement && !RefreshExistingTexture(context, originalViews[index], views[index].Get())) continue;
                    flags |= textureFlags[index];
                    if (index == 2) environmentPath = selected;
                    if (index == 3) {
                        layout = MaskLayoutFromPath(selected);
                        maskPath = selected;
                    }
                }
            }
            if (!replacement) {
                if (flags) {
                    TraceMaterialState(material, paths[3].empty() ? paths[0] : paths[3],
                        {layoutMagic, 0, flags, std::bit_cast<std::uint32_t>(originalScale)}, views);
                }
                return;
            }
            float scale = originalScale;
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
                if (!views[3]) views[3] = NamedMaskView(device, context, originalViews[3]);
                if (views[3]) {
                    const auto baseFormat = ViewDescription(originalViews[0]).Format;
                    auto* environment = views[2] ? views[2].Get() : originalViews[2];
                    const auto environmentView = ViewDescription(environment);
                    const auto environmentFormat = environmentView.Format;
                    if (NeedsSrgbDecode(views[0] ? ViewDescription(views[0].Get()).Format : baseFormat)) flags |= decodeBase;
                    if (NeedsSrgbDecode(baseFormat)) flags |= encodeSceneColor;
                    if (NeedsSrgbDecode(environmentFormat)) flags |= decodeEnvironment;
                    if (LinearFormat(environmentFormat) != environmentFormat) flags |= legacyEnvironment;
                    if (environmentView.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBE &&
                        environmentView.TextureCube.MipLevels > 1 &&
                        environmentFormat == DXGI_FORMAT_R16G16B16A16_FLOAT &&
                        EndsWithAscii(environmentPath, "_ibl.dds")) flags |= diffuseProbe;
                    // Skyrim binds a default cube even when the NIF has no cubemap.
                    if (!views[2] && SameTexturePath(paths[2], "BSShader_DefCubeMap")) flags |= useSceneEnvironment;
                    if (scale > 0.0f && (flags & (useSceneEnvironment | diffuseProbe)) == 0 &&
                        ((flags & (decodeEnvironment | legacyEnvironment)) != 0 ||
                            IsHdrEnvironment(environmentFormat))) {
                        views[irradianceIndex] = GetDiffuseIrradiance(context, device, environment,
                            (flags & decodeEnvironment) != 0);
                        if (views[irradianceIndex]) flags |= legacyDiffuseProbe;
                    }
                    MaterialMaps maps;
                    lighting = GetLightingValues(maskPath, &maps);
                    if (layout == MaskLayout::mro &&
                        (EndsWithAscii(maskPath, "_height_mro") || EndsWithAscii(maskPath, "_height_mro.dds")) && !MaterialPreviewBypassed())
                        flags |= heightMask;
                    const auto bindMap = [&](std::string_view path, UINT index, MaterialFlag flag, TextureColorSpace colorSpace) {
                        if (path.empty()) return;
                        views[index] = ReloadTexture(device, path, DXGI_FORMAT_UNKNOWN, colorSpace, false, true);
                        if (views[index]) flags |= flag;
                    };
                    bindMap(maps.fuzz, fuzzTextureIndex, fuzzTexture, TextureColorSpace::srgb);
                    bindMap(maps.coatColor, coatColorIndex, coatColorTexture, TextureColorSpace::srgb);
                    bindMap(maps.coatNormal, coatNormalIndex, coatNormalTexture, TextureColorSpace::linear);
                    if (lighting[15] > 0.f || (scale > 0.f && lighting[1] > 0.f && lighting[16] > 0.f)) {
                        if (DynamicProbeRequested())
                            ObserveDynamicProbeDraw(context, reinterpret_cast<const void*>(gameBase + rendererRva));
                        float opacity = 0.f;
                        views[dynamicProbeIndex] = DynamicProbeView(context, opacity);
                        if (views[dynamicProbeIndex]) {
                            flags |= dynamicProbe;
                            if (opacity < 1.f) {
                                flags |= probeTransition;
                                lighting[36] = opacity;
                            }
                        }
                    }
                } else {
                    layout = MaskLayout::none;
                    if (!reportedViewFailure.exchange(true)) {
                        logMessage("NativePBR: could not bind a named material; leaving the existing shader data in place.\n");
                    }
                }
            }

            if (layout == MaskLayout::none) {
                if (!flags) return;
                lighting = GetLightingValues({});
            }
            const bool advanced = (flags & heightMask) != 0 || lighting[10] > 0.f ||
                lighting[11] > 0.f || lighting[12] > 0.f || lighting[13] > 0.f ||
                lighting[18] > 0.f || lighting[26] != 0.f || lighting[28] > 0.f;
            bool usesBasic = false;
            if (layout != MaskLayout::none && !advanced && record) {
                if (ours) context->PSGetShader(&previousShader, nullptr, nullptr);
                if (previousShader.Get() == activeShader) {
                    const auto technique = Field<std::uint32_t>(record, 0);
                    if (auto* basic = ShaderForTechnique(device, technique, true)) {
                        usesBasic = true;
                        drawShader = basic;
                    }
                }
            }
            const MaterialState state{layoutMagic, static_cast<std::uint32_t>(layout),
                flags, std::bit_cast<std::uint32_t>(scale)};
            if (!BindMaterialState(context, device, state, views, lighting)) return;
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
            RestoreNamedMask();
            originalRestore(shader, material);
        }

        void RestoreTechnique(void* shader, std::uint32_t technique)
        {
            RestoreNamedMask();
            originalTechniqueRestore(shader, technique);
        }
    }

    MaskLayout MaskLayoutFromPath(std::string_view path)
    {
        if (EndsWithAscii(path, ".dds")) path.remove_suffix(4);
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
            }
            binding.installedShader = nullptr;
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

    bool InstallMaterialHooks(LogFunction log, PatchFunction patch)
    {
        const DWORD traceLength = GetEnvironmentVariableA("NATIVEPBR_TRACE_MATERIAL", traceMaterial, sizeof(traceMaterial));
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
                        std::snprintf(message, sizeof(message), "NativePBR: chaining %s from %s.\n",
                            label, name[0] ? name : "<unknown module>");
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
