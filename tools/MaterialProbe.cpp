#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <stdexcept>
#include <vector>

#include "../src/MaterialBinding.h"
#include "../src/DiffuseIrradiance.h"
#include "DynamicProbeBytecode.h"

namespace
{
    using Microsoft::WRL::ComPtr;
    using Color = std::array<float, 4>;
    constexpr Color clearColor{ -10, -10, -10, -10 };

    void Check(HRESULT result, const char* operation)
    {
        if (FAILED(result)) {
            std::fprintf(stderr, "%s: 0x%08lx\n", operation, static_cast<unsigned long>(result));
            throw std::runtime_error(operation);
        }
    }

    void Expect(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    bool Near(Color x, Color y, float tolerance = 0.0005f)
    {
        for (size_t channel = 0; channel < 4; ++channel) {
            if (!std::isfinite(x[channel]) || !std::isfinite(y[channel]) ||
                std::abs(x[channel] - y[channel]) > tolerance) return false;
        }
        return true;
    }

    struct Fixture
    {
        const UINT viewportSize;
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        ComPtr<ID3D11Texture2D> output, readback;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11ShaderResourceView> albedo, cutout, normal, environment;
        ComPtr<ID3D11Buffer> technique, material, geometry, frame, alphaTest;
        ComPtr<ID3D11Query> timestamps, startTime, endTime;
        const wchar_t* vertexShaderSource;
        float ambientLevel = 0.f;
        Color sunDirection{0.6f, 0, 0.8f, 0};

        Fixture(const wchar_t* vsPath, bool hardware) :
            viewportSize(hardware ? 384 : 96), vertexShaderSource(vsPath)
        {
            const auto driver = hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
            Check(D3D11CreateDevice(nullptr, driver, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &device, nullptr, &context), "Create D3D11 device");
            ComPtr<IDXGIDevice> dxgiDevice;
            ComPtr<IDXGIAdapter> adapter;
            DXGI_ADAPTER_DESC adapterDesc{};
            Check(device.As(&dxgiDevice), "Get DXGI device");
            Check(dxgiDevice->GetAdapter(&adapter), "Get DXGI adapter");
            Check(adapter->GetDesc(&adapterDesc), "Get adapter description");
            std::printf("Adapter: %ls, viewport: %u x %u\n", adapterDesc.Description, viewportSize, viewportSize);
            D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            Check(device->CreateQuery(&query, &timestamps), "Create timestamp batch");
            query.Query = D3D11_QUERY_TIMESTAMP;
            Check(device->CreateQuery(&query, &startTime), "Create start timestamp");
            Check(device->CreateQuery(&query, &endTime), "Create end timestamp");
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = viewportSize;
            desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            Check(device->CreateTexture2D(&desc, nullptr, &output), "Create render texture");
            Check(device->CreateRenderTargetView(output.Get(), nullptr, &target), "Create render target");
            desc.BindFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Check(device->CreateTexture2D(&desc, nullptr, &readback), "Create readback");

            SetVertexShader("Main");
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const float viewportExtent = static_cast<float>(viewportSize);
            const D3D11_VIEWPORT viewport{ 0, 0, viewportExtent, viewportExtent, 0, 1 };
            context->RSSetViewports(1, &viewport);

            const Color base{ 0.75f, 0.22f, 0.06f, 1 };
            const Color lowAlpha{ 0.75f, 0.22f, 0.06f, 0.25f };
            const Color upNormal{ 0.5f, 0.5f, 1, 0.5f };
            albedo = Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &base, sizeof(base), 1);
            cutout = Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &lowAlpha, sizeof(lowAlpha), 1);
            normal = Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &upNormal, sizeof(upNormal), 1);
            environment = Cube();

            D3D11_SAMPLER_DESC samplerDesc{};
            samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
            ComPtr<ID3D11SamplerState> sampler;
            Check(device->CreateSamplerState(&samplerDesc, &sampler), "Create sampler");
            ID3D11SamplerState* samplers[]{sampler.Get(), sampler.Get(), nullptr, nullptr, sampler.Get(), sampler.Get()};
            context->PSSetSamplers(0, 6, samplers);

            technique = Buffer(2);
            material = Buffer(9);
            geometry = Buffer(30);
            alphaTest = Buffer(1);
            frame = Buffer(43);
            const std::array<Color, 2> techniqueData{Color{0,0,0,1}, Color{512,0,512,0}};
            const std::array<Color, 43> frameData{};
            const Color testValue{0.5f,0,0,0};
            context->UpdateSubresource(technique.Get(), 0, nullptr, techniqueData.data(), 0, 0);
            context->UpdateSubresource(frame.Get(), 0, nullptr, frameData.data(), 0, 0);
            context->UpdateSubresource(alphaTest.Get(), 0, nullptr, testValue.data(), 0, 0);
            ID3D11Buffer* buffers[]{technique.Get(), material.Get(), geometry.Get()};
            context->PSSetConstantBuffers(0, 3, buffers);
            ID3D11Buffer* extra[]{alphaTest.Get(), frame.Get()};
            context->PSSetConstantBuffers(11, 2, extra);
        }

        ComPtr<ID3D11Buffer> Buffer(UINT vectors)
        {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = vectors * sizeof(Color);
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            ComPtr<ID3D11Buffer> result;
            Check(device->CreateBuffer(&desc, nullptr, &result), "Create constant buffer");
            return result;
        }

        ComPtr<ID3D11ShaderResourceView> Texture(DXGI_FORMAT format, const void* pixels, UINT pitch, UINT width)
        {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
            desc.Format = format;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA data{pixels, pitch, 0};
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<ID3D11ShaderResourceView> view;
            Check(device->CreateTexture2D(&desc, &data, &texture), "Create 2D input");
            Check(device->CreateShaderResourceView(texture.Get(), nullptr, &view), "Create 2D view");
            return view;
        }

        void SetVertexShader(const char* entry)
        {
            ComPtr<ID3DBlob> bytecode, error;
            const HRESULT compiled = D3DCompileFromFile(vertexShaderSource, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                entry, "vs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &bytecode, &error);
            if (error) std::fputs(static_cast<const char*>(error->GetBufferPointer()), stderr);
            Check(compiled, "Compile vertex fixture");
            ComPtr<ID3D11VertexShader> vertices;
            Check(device->CreateVertexShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(),
                nullptr, &vertices), "Create vertex fixture");
            context->VSSetShader(vertices.Get(), nullptr, 0);
        }

        ComPtr<ID3D11ShaderResourceView> Cube(UINT size = 2, float coarseRadiance = 0.35f,
            float negativeXScale = 1.0f, float fineRadiance = 1.0f, Color tint = {1,1,1,1}, float coverage = 1.f)
        {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = size;
            desc.ArraySize = 6;
            desc.MipLevels = size > 1 ? 2u : 1u;
            desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
            const Color bright{fineRadiance * tint[0], fineRadiance * tint[1], fineRadiance * tint[2], coverage};
            const Color coarse{coarseRadiance,coarseRadiance,coarseRadiance,coverage};
            const std::vector<Color> face(static_cast<size_t>(size) * size, bright);
            const UINT halfSize = size / 2;
            const std::vector<Color> coarseFace(static_cast<size_t>(halfSize) * halfSize, coarse);
            const float negativeXFineRadiance = negativeXScale * fineRadiance;
            const Color negativeXFine{negativeXFineRadiance * tint[0], negativeXFineRadiance * tint[1],
                negativeXFineRadiance * tint[2], coverage};
            const float negativeXCoarseRadiance = negativeXScale * coarseRadiance;
            const Color negativeXCoarse{negativeXCoarseRadiance, negativeXCoarseRadiance, negativeXCoarseRadiance, coverage};
            const std::vector<Color> negativeXFace(face.size(), negativeXFine);
            const std::vector<Color> negativeXCoarseFace(coarseFace.size(), negativeXCoarse);
            std::array<D3D11_SUBRESOURCE_DATA, 12> data{};
            for (UINT i = 0; i < 6; ++i) {
                // D3D11 cube face 1 is negative X.
                if (desc.MipLevels == 1) {
                    data[i] = {&coarse, static_cast<UINT>(sizeof(Color)), 0};
                } else {
                    data[2 * i] = {(i == 1 ? negativeXFace : face).data(), size * static_cast<UINT>(sizeof(Color)), 0};
                    data[2 * i + 1] = {(i == 1 ? negativeXCoarseFace : coarseFace).data(),
                        halfSize * static_cast<UINT>(sizeof(Color)), 0};
                }
            }
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<ID3D11ShaderResourceView> view;
            Check(device->CreateTexture2D(&desc, data.data(), &texture), "Create cube");
            D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
            viewDesc.Format = desc.Format;
            viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            viewDesc.TextureCube.MipLevels = desc.MipLevels;
            Check(device->CreateShaderResourceView(texture.Get(), &viewDesc, &view), "Create cube view");
            return view;
        }

        ComPtr<ID3D11PixelShader> Shader(const wchar_t* path)
        {
            ComPtr<ID3DBlob> bytecode;
            Check(D3DReadFileToBlob(path, &bytecode), "Read DXBC");
            ComPtr<ID3D11PixelShader> result;
            Check(device->CreatePixelShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(),
                nullptr, &result), "Create test DXBC");
            return result;
        }

        ComPtr<ID3D11ShaderResourceView> Mask(UINT8 red, UINT8 roughness, UINT8 blue, bool marked, bool shortMask = false,
            DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM)
        {
            constexpr UINT8 magic[]{80, 66, 82, 49};
            std::array<std::array<UINT8, 4>, 4> rows{};
            for (size_t i = 0; i < rows.size(); ++i) rows[i] = {red, roughness, blue, marked ? magic[i] : UINT8(255)};
            const UINT width = shortMask ? 1 : 4;
            return Texture(format, rows.data(), 4 * width, width);
        }

        ComPtr<ID3D11ShaderResourceView> CompressedMroMask()
        {
            // Two BC1 mips with different colors. Expose the second mip to
            // also check that a linear alias preserves the SRV's mip range.
            constexpr std::uint64_t firstBlock = (7 << 11) | (32 << 5) | 24;
            constexpr std::uint64_t secondBlock = (31 << 11) | (16 << 5) | 8;
            const D3D11_SUBRESOURCE_DATA data[]{ {&firstBlock, 8, 8}, {&secondBlock, 8, 8} };
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = 4;
            desc.ArraySize = desc.SampleDesc.Count = 1;
            desc.MipLevels = 2;
            desc.Format = DXGI_FORMAT_BC1_UNORM_SRGB;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> texture;
            Check(device->CreateTexture2D(&desc, data, &texture), "Create compressed sRGB mask with mips");
            D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
            viewDesc.Format = desc.Format;
            viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            viewDesc.Texture2D.MostDetailedMip = 1;
            viewDesc.Texture2D.MipLevels = 1;
            ComPtr<ID3D11ShaderResourceView> view;
            Check(device->CreateShaderResourceView(texture.Get(), &viewDesc, &view), "Create compressed mip view");
            return view;
        }

        void Bind(ID3D11PixelShader* shader, ID3D11ShaderResourceView* mask,
            float light, float env, bool invalidPoint, bool transparent, int pointLights = 0,
            bool legacyMaskPresent = true, float pointIntensity = 0.6f)
        {
            std::array<Color, 9> materialData{};
            materialData[2] = {env, legacyMaskPresent ? 1.0f : 0.0f, 0, 0};
            materialData[4] = {1, 1, 1, 40};
            std::array<Color, 30> geometryData{};
            geometryData[11][3] = geometryData[12][3] = geometryData[13][3] = ambientLevel;
            geometryData[0] = sunDirection;
            geometryData[1] = {light, light, light, 0};
            geometryData[3] = {1, 1, 1, 0};
            const int lightCount = std::abs(pointLights);
            geometryData[29][0] = invalidPoint ? 1.0f : static_cast<float>(lightCount);
            geometryData[22] = {1, 1, 1, 0};
            for (int index = 0; index < lightCount; ++index) {
                const float radius = pointLights < 0 ? 0.1f : 2.0f;
                geometryData[15 + index] = {static_cast<float>(index) * 0.3f - 0.5f, 0.25f, 0.7f, radius};
                geometryData[22 + index] = {pointIntensity, pointIntensity, pointIntensity, 0};
            }
            context->UpdateSubresource(material.Get(), 0, nullptr, materialData.data(), 0, 0);
            context->UpdateSubresource(geometry.Get(), 0, nullptr, geometryData.data(), 0, 0);
            ID3D11ShaderResourceView* resources[]{
                transparent ? cutout.Get() : albedo.Get(), normal.Get(), nullptr, nullptr, environment.Get(), mask
            };
            context->PSSetShaderResources(0, 6, resources);
            context->PSSetShader(shader, nullptr, 0);
            auto* rt = target.Get();
            context->OMSetRenderTargets(1, &rt, nullptr);
        }

        void SetLightingClamps(float postLit, float postSpecular)
        {
            const std::array<Color, 2> data{Color{0,0,0,1}, Color{postLit,0,postSpecular,0}};
            context->UpdateSubresource(technique.Get(), 0, nullptr, data.data(), 0, 0);
        }

        void Tune(Color scene, Color surface, float microShadows = 0.f, float vertexAO = 1.f,
            std::uint32_t extraFlags = 0, float wet = 0.f, float flow = 0.f, Color layers = {}, Color extension = {1, 0.04f, 0, 0},
            Color detail = {}, Color indirect = {}, Color rain = {}, UINT layout = 0, Color coat = {}, float transition = 0.f)
        {
            using Word = std::array<std::uint32_t, 4>;
            const std::array data{Word{0x4E504252, layout, 1024 | extraFlags, 0}, std::bit_cast<Word>(scene),
                std::bit_cast<Word>(surface), std::bit_cast<Word>(Color{microShadows, 1.f - vertexAO, wet, flow}),
                std::bit_cast<Word>(layers), std::bit_cast<Word>(extension), std::bit_cast<Word>(detail),
                std::bit_cast<Word>(indirect), std::bit_cast<Word>(rain), std::bit_cast<Word>(coat),
                std::bit_cast<Word>(Color{transition, 0, 0, 0})};
            const D3D11_BUFFER_DESC bufferDesc{sizeof(data), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
            const D3D11_SUBRESOURCE_DATA initial{data.data(), 0, 0};
            ComPtr<ID3D11Buffer> buffer;
            Check(device->CreateBuffer(&bufferDesc, &initial, &buffer), "Create menu state buffer");
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format = DXGI_FORMAT_R32G32B32A32_UINT;
            desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            desc.Buffer.NumElements = static_cast<UINT>(data.size());
            ComPtr<ID3D11ShaderResourceView> view;
            Check(device->CreateShaderResourceView(buffer.Get(), &desc, &view), "Create menu state view");
            context->PSSetShaderResources(122, 1, view.GetAddressOf());
        }

        Color Read()
        {
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->CopyResource(readback.Get(), output.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            Check(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read rendered pixels");
            const auto* row = reinterpret_cast<const Color*>(
                static_cast<const unsigned char*>(mapped.pData) + mapped.RowPitch * (viewportSize / 2));
            const Color result = row[viewportSize / 2];
            context->Unmap(readback.Get(), 0);
            return result;
        }

        Color Draw(ID3D11PixelShader* shader, ID3D11ShaderResourceView* mask,
            float light, float env, bool invalidPoint = false, bool transparent = false, int pointLights = 0,
            float pointIntensity = 0.6f)
        {
            Bind(shader, mask, light, env, invalidPoint, transparent, pointLights, true, pointIntensity);
            context->ClearRenderTargetView(target.Get(), clearColor.data());
            context->Draw(3, 0);
            return Read();
        }

        Color DrawNamed(ID3D11PixelShader* shader, ID3D11ShaderResourceView* mask, std::string_view path,
            bool legacyMaskPresent = true, bool decodeBaseSrgb = false)
        {
            Bind(shader, legacyMaskPresent ? mask : nullptr, 0, 1, false, false, 0, legacyMaskPresent);
            auto* existingBuffer = alphaTest.Get();
            auto* existingView = normal.Get();
            context->PSSetConstantBuffers(13, 1, &existingBuffer);
            context->PSSetShaderResources(122, 1, &existingView);
            context->PSSetShaderResources(126, 1, &existingView);
            Expect(NativePbr::BindNamedMask(context.Get(), mask, NativePbr::MaskLayoutFromPath(path), decodeBaseSrgb),
                "Named mask was not bound");
            // Reproduce the later constant-buffer write seen in Skyrim with ENB.
            ID3D11Buffer* clearedBuffer = nullptr;
            context->PSSetConstantBuffers(13, 1, &clearedBuffer);
            context->ClearRenderTargetView(target.Get(), clearColor.data());
            context->Draw(3, 0);
            NativePbr::RestoreNamedMask();
            ComPtr<ID3D11Buffer> restoredBuffer;
            ComPtr<ID3D11ShaderResourceView> restoredState;
            ComPtr<ID3D11ShaderResourceView> restoredView;
            context->PSGetConstantBuffers(13, 1, &restoredBuffer);
            context->PSGetShaderResources(122, 1, &restoredState);
            context->PSGetShaderResources(126, 1, &restoredView);
            Expect(!restoredBuffer && restoredState.Get() == existingView && restoredView.Get() == existingView,
                "Named mask did not restore pre-existing D3D bindings");
            return Read();
        }

        template<class T>
        T Query(ID3D11Query* query)
        {
            T data{};
            const auto deadline = GetTickCount64() + 10000;
            for (;;) {
                const auto result = context->GetData(query, &data, sizeof(data), 0);
                Check(result, "Read GPU query");
                if (result == S_OK) return data;
                Expect(GetTickCount64() < deadline, "D3D11 timestamp timed out");
                Sleep(0);
            }
        }

        double Batch(ID3D11PixelShader* shader, ID3D11ShaderResourceView* mask, int pointLights,
            bool transparent = false, float directional = 1.0f)
        {
            Bind(shader, mask, directional, 1, false, transparent, pointLights);
            context->Begin(timestamps.Get());
            context->End(startTime.Get());
            for (int draw = 0; draw < 200; ++draw) context->Draw(3, 0);
            context->End(endTime.Get());
            context->End(timestamps.Get());
            const auto interval = Query<D3D11_QUERY_DATA_TIMESTAMP_DISJOINT>(timestamps.Get());
            const auto first = Query<UINT64>(startTime.Get());
            const auto last = Query<UINT64>(endTime.Get());
            if (interval.Disjoint || interval.Frequency == 0 || first >= last) return 0;
            return 1000.0 * static_cast<double>(last - first) / static_cast<double>(interval.Frequency);
        }
    };

    void CheckMenuTuning(const wchar_t* vertexShader, const wchar_t* oldShader, const wchar_t* newShader, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto old = fixture.Shader(oldShader);
        const auto shader = fixture.Shader(newShader);
        const auto metal = fixture.Mask(255, 170, 255, true);
        const auto legacy = fixture.Mask(255, 170, 255, false);
        fixture.SetLightingClamps(4.f, 4.f);
        fixture.environment = fixture.Cube(2, 0.5f);
        fixture.ambientLevel = 0.3f;

        const auto tune = [&](Color scene, Color surface) {
            fixture.Tune(scene, surface);
        };

        constexpr Color neutralScene{0, 1, 0, 1};
        constexpr Color neutralSurface{0, 1, 1, 1};
        const auto original = fixture.Draw(old.Get(), metal.Get(), 0, 0.5f);
        const auto legacyColor = fixture.Draw(shader.Get(), legacy.Get(), 0.3f, 0.5f);
        tune(neutralScene, neutralSurface);
        const auto baseline = fixture.Draw(shader.Get(), metal.Get(), 0, 0.5f);
        Expect(Near(original, baseline), "Neutral menu values changed the previous shader");
        tune({1, 1, 0, 1}, neutralSurface);
        const auto brighter = fixture.Draw(shader.Get(), metal.Get(), 0, 0.5f);
        Expect(brighter[0] > baseline[0] && std::abs(brighter[0] - 2 * baseline[0]) < 0.0005f,
            "A +1 EV menu setting did not double linear PBR scene output");
        Expect(Near(legacyColor, fixture.Draw(shader.Get(), legacy.Get(), 0.3f, 0.5f)),
            "Menu setting affected a non-PBR legacy material");

        tune({0, 0, 0, 1}, neutralSurface);
        Expect(Near(fixture.Draw(shader.Get(), metal.Get(), 0, 0.5f), {0,0,0,1}),
            "Environment slider did not remove reflection");
        fixture.environment = fixture.Cube(2, 0.f);
        tune(neutralScene, neutralSurface);
        const auto dimCube = fixture.Draw(shader.Get(), metal.Get(), 0, 0.5f);
        tune({0, 1, 0.8f, 1}, neutralSurface);
        const auto fill = fixture.Draw(shader.Get(), metal.Get(), 0, 0.5f);
        Expect(fill[0] > dimCube[0] + 0.005f, "Low-frequency reflection fill did not brighten a dim cube");
        Expect(Near(fixture.Draw(shader.Get(), metal.Get(), 0, 0), {0,0,0,1}),
            "Reflection fill ignored a disabled material environment scale");

        tune(neutralScene, neutralSurface);
        const auto direct = fixture.Draw(shader.Get(), metal.Get(), 0.5f, 0);
        tune(neutralScene, {0, 0, 1, 1});
        Expect(direct[0] > 0.01f && Near(fixture.Draw(shader.Get(), metal.Get(), 0.5f, 0), {0,0,0,1}),
            "Direct highlight slider did not control the metal's direct response");
        fixture.sunDirection = {0.15f, 0, 0.988686f, 0};
        const auto polishedMetal = fixture.Mask(255, 0, 255, true);
        const auto referenceRoughness = fixture.Mask(255, 51, 255, true);
        tune(neutralScene, neutralSurface);
        const auto reference = fixture.Draw(shader.Get(), referenceRoughness.Get(), 0.01f, 0);
        tune(neutralScene, {0.2f, 1, 1, 1});
        Expect(reference[0] > 0.005f && Near(reference,
            fixture.Draw(shader.Get(), polishedMetal.Get(), 0.01f, 0)),
            "Roughness offset was not applied to the raw authored value");
        std::printf("Neutral %.5f, +1 EV %.5f, dim cube %.5f, fill %.5f, direct %.5f\n",
            baseline[0], brighter[0], dimCube[0], fill[0], direct[0]);
    }
    void CheckMicroShadows(const wchar_t* vertexShader, const wchar_t* oldShader, const wchar_t* newShader, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto old = fixture.Shader(oldShader);
        const auto shader = fixture.Shader(newShader);
        const auto crevice = fixture.Mask(64, 148, 0, true);
        const auto deepCrevice = fixture.Mask(0, 148, 0, true);
        const auto metal = fixture.Mask(64, 148, 255, true);
        const auto open = fixture.Mask(255, 148, 0, true);
        const auto legacy = fixture.Mask(64, 148, 0, false);
        fixture.sunDirection = {0.916515f, 0, 0.4f, 0};
        fixture.SetLightingClamps(4.f, 4.f);
        constexpr Color scene{0, 1, 0, 1};
        constexpr Color surface{0, 1, 1, 1};

        const auto draw = [&](ID3D11ShaderResourceView* mask, float strength, float sun, int points = 0) {
            fixture.Tune(scene, surface, strength);
            return fixture.Draw(shader.Get(), mask, sun, 0, false, false, points);
        };
        const auto off = draw(crevice.Get(), 0, 1);
        Expect(Near(off, fixture.Draw(old.Get(), crevice.Get(), 1, 0)), "Disabled micro shadows changed 0.21 output");
        const auto half = draw(crevice.Get(), 0.5f, 1);
        const auto full = draw(crevice.Get(), 1, 1);
        Expect(off[0] > half[0] && half[0] > full[0] && std::abs(half[0] - (off[0] + full[0]) * 0.5f) < 0.0005f,
            "Micro-shadow strength did not blend directional light linearly");
        Expect(draw(metal.Get(), 1, 1)[0] < draw(metal.Get(), 0, 1)[0], "Metal direct highlights were not occluded");
        const auto pointOff = draw(deepCrevice.Get(), 0, 0, 1);
        const auto pointOn = draw(deepCrevice.Get(), 1, 0, 1);
        Expect(pointOff[0] > pointOn[0] + 0.001f, "Point light was not occluded");
        Expect(Near(draw(open.Get(), 1, 1), draw(open.Get(), 0, 1)), "Full AO visibility was attenuated");
        Expect(Near(draw(legacy.Get(), 1, 1), draw(legacy.Get(), 0, 1)), "Legacy material received micro shadows");
        fixture.ambientLevel = 0.5f;
        Expect(Near(draw(crevice.Get(), 1, 0), draw(crevice.Get(), 0, 0)), "Ambient lighting received micro shadows");
        std::printf("Directional off/half/full %.5f/%.5f/%.5f, point off/on %.5f/%.5f\n",
            off[0], half[0], full[0], pointOff[0], pointOn[0]);
    }

    void CheckVertexAO(const wchar_t* vertexShader, const wchar_t* oldShader, const wchar_t* newShader, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto old = fixture.Shader(oldShader);
        const auto shader = fixture.Shader(newShader);
        const auto orm = fixture.Mask(255, 160, 0, true);
        const auto legacy = fixture.Mask(255, 160, 0, false);
        fixture.SetLightingClamps(4.f, 4.f);
        constexpr Color scene{0, 1, 0, 1};
        constexpr Color surface{0, 0, 1, 1};
        const auto draw = [&](float strength, ID3D11ShaderResourceView* mask) {
            fixture.Tune(scene, surface, 0, strength);
            return fixture.Draw(shader.Get(), mask, 0.8f, 0);
        };
        fixture.SetVertexShader("TintedVertex");
        const auto authored = draw(1, orm.Get());
        const auto previous = fixture.Draw(old.Get(), orm.Get(), 0.8f, 0);
        const auto unoccluded = draw(0, orm.Get());
        const auto half = draw(0.5f, orm.Get());
        Expect(authored[0] > 0.005f && Near(authored, previous), "Default vertex AO changed the authored output");
        for (size_t channel = 0; channel < 3; ++channel) {
            Expect(std::abs(unoccluded[channel] - 4 * authored[channel]) < 0.0005f,
                "Removing vertex AO failed to preserve the colored tint");
            Expect(std::abs(half[channel] - (authored[channel] + unoccluded[channel]) * 0.5f) < 0.0005f,
                "Vertex AO did not interpolate linearly");
        }
        Expect(Near(draw(1, legacy.Get()), draw(0, legacy.Get())), "Vertex AO slider changed a legacy material");
        fixture.SetVertexShader("BlackVertex");
        Expect(Near(draw(1, orm.Get()), {0, 0, 0, 1}), "Pure black ceased to be black at full strength");
        const auto clearedBlack = draw(0, orm.Get());
        fixture.SetVertexShader("Main");
        const auto open = draw(1, orm.Get());
        Expect(open[0] > 0.005f && Near(open, clearedBlack) && Near(open, draw(0, orm.Get())),
            "Neutral vertices or pure black with AO disabled deviated from white");
        std::printf("Vertex AO authored/half/removed red %.5f/%.5f/%.5f, cleared black red %.5f\n",
            authored[0], half[0], unoccluded[0], clearedBlack[0]);
    }

    void CheckSurfaceLayers(const wchar_t* vertexShader, const wchar_t* oldShader, const wchar_t* newShader, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto old = fixture.Shader(oldShader);
        const auto shader = fixture.Shader(newShader);
        const auto orm = fixture.Mask(255, 160, 0, true);
        const auto legacy = fixture.Mask(255, 160, 0, false);
        fixture.SetLightingClamps(8.f, 8.f);
        fixture.ambientLevel = 0.25f;
        const auto draw = [&](float wet, float flow, Color layers, ID3D11ShaderResourceView* mask) {
            fixture.Tune({0, 1, 0, 1}, {0, 1, 1, 1}, 0, 1, 32768, wet, flow, layers);
            return fixture.Draw(shader.Get(), mask, 0.35f, 0);
        };
        const auto dry = draw(0, 0, {}, orm.Get());
        Expect(Near(dry, fixture.Draw(old.Get(), orm.Get(), 0.35f, 0)), "Dry neutral baseline changed");
        const auto wet = draw(1, 0, {}, orm.Get());
        Expect(wet[0] < dry[0], "Wet diffuse darkening missing");
        fixture.SetVertexShader("GrazingView");
        const auto bare = draw(0, 0, {}, orm.Get());
        const auto fuzz = draw(0, 0, {1, 0, 0.45f, 0}, orm.Get());
        Expect(!Near(bare, fuzz), "Grazing fuzz had no effect");
        Expect(Near(draw(1, 0, {1, 0, 0.45f, 0}, orm.Get()), draw(1, 0, {}, orm.Get())),
            "A fully wet upward-facing layer did not flatten fuzz");
        Expect(Near(draw(1, 1, {1, 1, 0.45f, 0}, legacy.Get()), draw(0, 0, {}, legacy.Get())),
            "Legacy material received new surface layers");
        fixture.SetVertexShader("SurfaceLayersVertex");
        fixture.sunDirection = {0.96f, 0.f, 0.28f, 0.f};
        const auto glintBaseline = draw(0, 0, {}, orm.Get());
        const auto glint = draw(0, 0, {0, 1, 0.45f, 0}, orm.Get());
        Expect(glint[0] > glintBaseline[0], "Resolved reflective flake did not brighten the highlight");
        fixture.SetVertexShader("UnresolvedFlakes");
        Expect(Near(draw(0, 0, {}, orm.Get()), draw(0, 0, {0, 1, 0.45f, 0}, orm.Get())),
            "Minified flakes should fade out");
        fixture.SetVertexShader("SurfaceLayersVertex");

        fixture.sunDirection = {0.3f, 0.7f, 0.648074f, 0.f};
        const auto flowPhase = [&](float phase) {
            D3D11_BUFFER_DESC bufferDesc{sizeof(float), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
            D3D11_SUBRESOURCE_DATA initial{&phase, 0, 0};
            ComPtr<ID3D11Buffer> buffer;
            Check(fixture.device->CreateBuffer(&bufferDesc, &initial, &buffer), "Create rain clock test buffer");
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format = DXGI_FORMAT_R32_FLOAT;
            desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            desc.Buffer.NumElements = 1;
            ComPtr<ID3D11ShaderResourceView> view;
            Check(fixture.device->CreateShaderResourceView(buffer.Get(), &desc, &view), "Create rain clock test view");
            fixture.context->PSSetShaderResources(119, 1, view.GetAddressOf());
            return draw(0, 1, {}, orm.Get());
        };
        const auto first = flowPhase(0.f);
        const auto second = flowPhase(0.5f);
        Expect(!Near(first, second), "Rain clock did not animate highlights");
        std::printf("Dry/wet %.5f/%.5f, bare/fuzz %.5f/%.5f, glint %.5f/%.5f, flow %.5f/%.5f\n",
            dry[0], wet[0], bare[0], fuzz[0], glintBaseline[0], glint[0], first[0], second[0]);
    }

    void CheckAdvancedMaterials(const wchar_t* vertexShader, const wchar_t* oldShader,
        const wchar_t* newShader, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto old = fixture.Shader(oldShader);
        const auto shader = fixture.Shader(newShader);
        const auto orm = fixture.Mask(255, 140, 0, true);
        const Color zeroCoverage{0, 1, 0, 0};
        const Color greenFuzz{0, 1, 0, 1};
        const auto clearMap = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &zeroCoverage, sizeof(Color), 1);
        const auto fuzzMap = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &greenFuzz, sizeof(Color), 1);
        fixture.SetLightingClamps(8.f, 8.f);
        fixture.SetVertexShader("GrazingView");
        fixture.ambientLevel = 0.25f;
        fixture.sunDirection = {0, 0, -1, 0};
        const auto render = [&](ID3D11ShaderResourceView* fuzz, float scatter) {
            fixture.context->PSSetShaderResources(118, 1, &fuzz);
            fixture.Tune({0, 1, 0, 1}, {0, 1, 1, 1}, 0, 1,
                131072u | (fuzz ? 32768u | 262144u : 0u), 0, 0,
                {1, 0, 0.45f, 0}, {1, 0.04f, 0, 0}, {192, 0.1f, 0.25f, 1}, {1, 1, scatter, 0});
            return fixture.Draw(shader.Get(), orm.Get(), 0.5f, 0);
        };
        const auto neutral = render(nullptr, 0);
        Expect(Near(neutral, fixture.Draw(old.Get(), orm.Get(), 0.5f, 0)), "New effects changed the disabled output");
        Expect(Near(neutral, render(clearMap.Get(), 0)), "Zero-alpha fuzz changed the base material");
        const auto covered = render(fuzzMap.Get(), 0);
        Expect(covered[1] > neutral[1] && covered[0] < neutral[0], "Fuzz texture color or mask did not affect lighting");
        const auto thin = render(nullptr, 1);
        Expect(thin[0] > neutral[0] + 0.01f, "Thin transmission did not respond to backlighting");
        fixture.sunDirection = {1, 0, 0, 0};
        const auto wrapped = render(nullptr, -1);
        Expect(wrapped[0] > render(nullptr, 0)[0] + 0.01f, "Subsurface did not soften the light terminator");

        fixture.SetVertexShader("GrazingView");
        fixture.sunDirection = {0, 0, 1, 0};
        const std::array<Color, 2> stripe{Color{0, 0, 0, 1}, Color{0.9f, 0.9f, 0.9f, 1}};
        fixture.albedo = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, stripe.data(), sizeof(stripe), 2);
        const auto drawHeight = [&](float height, bool enabled) {
            const Color maskPixel{0, 0.5f, 1, height};
            const auto mask = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &maskPixel, sizeof(Color), 1);
            fixture.context->PSSetShaderResources(126, 1, mask.GetAddressOf());
            fixture.Tune({0, 1, 0, 1}, {0, 1, 1, 1}, 0, 1, enabled ? 524288u : 0u,
                0, 0, {}, {1, 0.04f, 0, 0}, {}, {}, {}, 2);
            return fixture.Draw(shader.Get(), mask.Get(), 0.5f, 0);
        };
        Expect(Near(drawHeight(0.f, false), drawHeight(1.f, true)), "White height displaced the surface");
        Expect(!Near(drawHeight(0.f, true), drawHeight(0.f, false)), "MRO alpha did not displace material UVs");
        std::printf("Advanced material pixel checks passed: neutral, fuzz texture/alpha, thin, subsurface, height.\n");
    }

    void CheckCoatTextures(const wchar_t* vertexShader, const wchar_t* shaderPath, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto shader = fixture.Shader(shaderPath);
        const auto orm = fixture.Mask(255, 180, 0, true);
        fixture.SetLightingClamps(8.f, 8.f);
        const Color gray{0.4f, 0.4f, 0.4f, 1.f};
        fixture.albedo = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, gray.data(), sizeof(Color), 1);
        const auto texture = [&](const Color& texel) {
            return fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, texel.data(), sizeof(Color), 1);
        };
        const auto clear = texture({0.4f, 0.8f, 1.f, 0.f});
        const auto colored = texture({0.4f, 0.8f, 1.f, 1.f});
        const auto flat = texture({0.5f, 0.5f, 1.f, 1.f});
        const auto tilted = texture({0.8f, 0.5f, 0.9f, 1.f});
        const auto draw = [&](float weight, ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* normal,
            float light, float env, float f0 = 0.04f) {
            fixture.context->PSSetShaderResources(117, 1, &color);
            fixture.context->PSSetShaderResources(116, 1, &normal);
            const UINT flags = 65536u | 1048576u | (color ? 2097152u : 0u) | (normal ? 4194304u : 0u);
            fixture.Tune({0,1,0,1}, {0,1,1,1}, 0, 1, flags, 0, 0,
                {}, {1,0.04f,weight,0.3f}, {}, {}, {}, 0, {1,1,1,f0});
            return fixture.Draw(shader.Get(), orm.Get(), light, env);
        };
        fixture.ambientLevel = 0.32f;
        const auto noCoat = draw(0, nullptr, nullptr, 0.3f, 1);
        Expect(Near(noCoat, draw(1, clear.Get(), tilted.Get(), 0.3f, 1)), "Zero coverage did not preserve the substrate");
        const auto neutralCoat = draw(1, nullptr, nullptr, 0, 0);
        const auto coloredCoat = draw(1, colored.Get(), nullptr, 0, 0);
        Expect(coloredCoat[0] < neutralCoat[0] * 0.5f && Near(
            {neutralCoat[2], 0, 0, 1}, {coloredCoat[2], 0, 0, 1}), "Coat color did not tint substrate transmission");
        fixture.ambientLevel = 0;
        fixture.sunDirection = {0,0,1,0};
        Expect(draw(1, nullptr, flat.Get(), 0.2f, 0)[0] > draw(1, nullptr, tilted.Get(), 0.2f, 0)[0],
            "Coat normal did not redirect direct specular");
        Expect(draw(1, nullptr, flat.Get(), 0.2f, 0, 0.08f)[0] >
            draw(1, nullptr, flat.Get(), 0.2f, 0)[0], "Coat F0 did not adjust the normal-incidence highlight");

        const auto full = texture({0.4f, 0, 1, 1});
        const auto zero = texture({0.4f, 0, 1, 0});
        const auto drawRmaos = [&](ID3D11ShaderResourceView* mask) {
            fixture.context->PSSetShaderResources(126, 1, &mask);
            fixture.Tune({0,1,0,1}, {0,1,1,1}, 0, 1, 0, 0, 0, {}, {1,0.04f,0,0}, {}, {}, {}, 3);
            return fixture.Draw(shader.Get(), mask, 0.5f, 0);
        };
        Expect(drawRmaos(full.Get())[0] > drawRmaos(zero.Get())[0], "RMAOS Alpha did not scale dielectric F0");
        Expect(NativePbr::MaskLayoutFromPath("textures/Armor/Test_RMAOS.DDS") == NativePbr::MaskLayout::rmaos,
            "RMAOS asset suffix not recognized");
        std::puts("Coat coverage, tint, independent normal, F0 and RMAOS Alpha passed.");
    }

    void CheckEnvironmentEffects(const wchar_t* vertexShader, const wchar_t* shaderPath, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto shader = fixture.Shader(shaderPath);
        const auto orm = fixture.Mask(255, 160, 0, true);
        fixture.SetLightingClamps(8.f, 8.f);
        fixture.ambientLevel = 0.25f;
        fixture.sunDirection = {0.6f, 0, 0.8f, 0};
        fixture.SetVertexShader("RainRippleVertex");

        ComPtr<ID3D11SamplerState> shadowSampler;
        fixture.context->PSGetSamplers(5, 1, shadowSampler.GetAddressOf());
        fixture.context->PSSetSamplers(14, 1, shadowSampler.GetAddressOf());
        const Color lit{1, 1, 1, 1}, shadowed{};
        const auto litView = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &lit, sizeof(Color), 1);
        const auto shadowView = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &shadowed, sizeof(Color), 1);
        const auto draw = [&](ID3D11ShaderResourceView* shadow, float indirectShadow, float wet, Color rain, float sun = 0.f) {
            fixture.context->PSSetShaderResources(14, 1, &shadow);
            fixture.Tune({0, 1, 0, 1}, {0, 1, 1, 1}, 0, 1, 131072 | 32768,
                wet, 0, {}, {1, 0.04f, 0, 0}, {}, {0, 0, 0, indirectShadow}, rain);
            return fixture.Draw(shader.Get(), orm.Get(), sun, 0);
        };
        const auto shadeNeutral = draw(shadowView.Get(), 0, 0, {});
        const auto shadeEnabled = draw(shadowView.Get(), 1, 0, {});
        Expect(shadeEnabled[0] < shadeNeutral[0] * 0.5f, "Directional shadow did not attenuate indirect light");
        Expect(Near(shadeNeutral, draw(litView.Get(), 1, 0, {})), "Indirect shadow dimmed a lit surface");
        const auto exposed = draw(litView.Get(), 0, 1, {0, 0, 1, 0});
        Expect(exposed[0] < shadeNeutral[0], "Exposed rainy surface did not darken");
        Expect(Near(shadeNeutral, draw(shadowView.Get(), 0, 1, {0, 0, 1, 0})), "Shelter did not suppress wetness");
        const auto wetHighlight = draw(litView.Get(), 0, 1, {}, 0.5f);
        Expect(!Near(wetHighlight, draw(litView.Get(), 0, 1, {0, 1, 0, 0}, 0.5f)), "Water film did not change reflection roughness");

        const auto ripplePhase = [&](float phase) {
            const D3D11_BUFFER_DESC bufferDesc{sizeof(float), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
            const D3D11_SUBRESOURCE_DATA initial{&phase, 0, 0};
            ComPtr<ID3D11Buffer> buffer;
            Check(fixture.device->CreateBuffer(&bufferDesc, &initial, &buffer), "Create ripple phase buffer");
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format = DXGI_FORMAT_R32_FLOAT;
            desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            desc.Buffer.NumElements = 1;
            ComPtr<ID3D11ShaderResourceView> view;
            Check(fixture.device->CreateShaderResourceView(buffer.Get(), &desc, &view), "Create ripple phase view");
            fixture.context->PSSetShaderResources(119, 1, view.GetAddressOf());
            return draw(litView.Get(), 0, 1, {1, 0, 0, 0}, 0.5f);
        };
        Expect(!Near(ripplePhase(0.5f), ripplePhase(0.95f)), "Rain ripple did not animate the normal");
        std::printf("Environment pixel checks passed: indirect shadow, shelter, puddle and rain ripple.\n");
    }

    void CheckProbeDiffuse(const wchar_t* vertexShader, const wchar_t* oldShader, const wchar_t* newShader, bool hardware, bool basic)
    {
        Fixture fixture(vertexShader, hardware);
        const auto old = fixture.Shader(oldShader);
        const auto shader = fixture.Shader(newShader);
        const auto dielectric = fixture.Mask(255, 80, 0, true);
        const auto occluded = fixture.Mask(0, 80, 0, true);
        const auto metal = fixture.Mask(255, 80, 255, true);
        const auto captured = fixture.Cube(1, 0.6f);
        const auto uncovered = fixture.Cube(1, 0.f, 1, 0, {1,1,1,1}, 0);
        fixture.ambientLevel = 0.08f;
        fixture.SetLightingClamps(8.f, 8.f);
        const auto draw = [&](ID3D11ShaderResourceView* mask, ID3D11ShaderResourceView* environment,
            float indirect, float specular, float f0, float sunlight, float env, float fuzz = 0.f, float opacity = 1.f) {
            const UINT flags = 65536 | (environment ? 16384 : 0) | (fuzz > 0 ? 32768 : 0) | (opacity < 1.f ? 8388608 : 0);
            fixture.Tune({0, 1, 0, 1}, {0, 1, 1, 1}, 0, 1, flags, 0, 0, {fuzz, 0, 0.45f, indirect},
                {specular, f0, 0, 0}, {}, {}, {}, 0, {}, opacity);
            fixture.context->PSSetShaderResources(120, 1, &environment);
            return fixture.Draw(shader.Get(), mask, sunlight, env);
        };
        const auto neutral = draw(dielectric.Get(), nullptr, 0, 1, 0.04f, 0, 0);
        Expect(Near(neutral, fixture.Draw(old.Get(), dielectric.Get(), 0, 0)), "Default diffuse output changed");
        const auto bounce = draw(dielectric.Get(), captured.Get(), 1, 0, 0.04f, 0, 0);
        Expect(bounce[0] > neutral[0] + 0.01f, "Dynamic probe did not contribute diffuse lighting");
        Expect(Near(neutral, draw(dielectric.Get(), captured.Get(), 1, 0, 0.04f, 0, 0, 0, 0)),
            "Zero transition did not preserve ambient diffuse fallback");
        const auto halfBounce = draw(dielectric.Get(), captured.Get(), 1, 0, 0.04f, 0, 0, 0, 0.5f);
        Expect(std::abs(halfBounce[0] - 0.5f * (neutral[0] + bounce[0])) < 0.0005f,
            "Diffuse did not blend through the transition midpoint");
        Expect(Near(neutral, draw(dielectric.Get(), uncovered.Get(), 1, 0, 0.04f, 0, 0)),
            "Uncovered probe dimmed the authored diffuse fallback");
        Expect(Near(draw(occluded.Get(), captured.Get(), 1, 0, 0.04f, 0, 0), {0,0,0,1}),
            "Dynamic diffuse bypassed material AO");
        Expect(Near(draw(metal.Get(), captured.Get(), 1, 0, 0.04f, 0, 0), {0,0,0,1}),
            "Dynamic diffuse lit a pure metal substrate");
        const auto staticReflection = draw(metal.Get(), nullptr, 0, 0, 0.04f, 0, 1);
        Expect(Near(staticReflection, draw(metal.Get(), captured.Get(), 0, 0, 0.04f, 0, 1)),
            "Zero probe specular strength did not preserve the authored reflection");
        const auto probeReflection = draw(metal.Get(), captured.Get(), 0, 1, 0.04f, 0, 1);
        Expect(!Near(staticReflection, probeReflection), "Probe specular blend did not reach the material");
        Expect(Near(staticReflection, draw(metal.Get(), captured.Get(), 0, 1, 0.04f, 0, 1, 0, 0)),
            "Zero transition did not preserve static specular fallback");
        const auto halfReflection = draw(metal.Get(), captured.Get(), 0, 1, 0.04f, 0, 1, 0, 0.5f);
        Expect(std::abs(halfReflection[0] - 0.5f * (staticReflection[0] + probeReflection[0])) < 0.0005f,
            "Specular did not blend through the transition midpoint");
        fixture.sunDirection = {0, 0, 1, 0};
        const auto originalF0 = draw(dielectric.Get(), nullptr, 0, 0, 0.04f, 0.05f, 0);
        const auto strongerF0 = draw(dielectric.Get(), nullptr, 0, 0, 0.12f, 0.05f, 0);
        Expect(strongerF0[0] > originalF0[0], "Dielectric reflection did not respond to F0");
        Expect(Near(draw(metal.Get(), nullptr, 0, 0, 0.04f, 0.05f, 0),
            draw(metal.Get(), nullptr, 0, 0, 0.12f, 0.05f, 0)), "Dielectric tuning altered pure metal F0");
        if (!basic) {
            fixture.SetVertexShader("GrazingView");
            Expect(draw(metal.Get(), nullptr, 0, 0, 0.04f, 0, 0, 1)[0] > 0.002f,
                "Ambient fuzz absent above a metal substrate");
        }
        std::printf("Diffuse baseline/probe %.5f/%.5f, F0 .04/.12 output %.5f/%.5f\n",
            neutral[0], bounce[0], originalF0[0], strongerF0[0]);
    }

    void CheckClearcoat(const wchar_t* vertexShader, const wchar_t* oldShader, const wchar_t* newShader,
        bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto old = fixture.Shader(oldShader);
        const auto shader = fixture.Shader(newShader);
        const auto dielectric = fixture.Mask(255, 204, 0, true);
        const auto legacy = fixture.Mask(255, 204, 0, false);
        const auto probe = fixture.Cube(2, 1.55f, 1.0f, 2.0f, {0.35f, 0.65f, 1.0f, 1.0f});
        fixture.environment = fixture.Cube(2, 0.05f, 1.0f, 2.0f, {1.0f, 0.35f, 0.1f, 1.0f});
        fixture.sunDirection = {0, 0, 1, 0};
        fixture.SetLightingClamps(8.f, 8.f);
        const auto draw = [&](float coat, float roughness, float direct, float env,
            ID3D11ShaderResourceView* mask, ID3D11ShaderResourceView* dynamic = nullptr) {
            fixture.Tune({0, 1, 0, 1}, {0, 1, 1, 1}, 0, 1, 65536 | (dynamic ? 16384 : 0), 0, 0, {},
                {1, 0.04f, coat, roughness});
            fixture.context->PSSetShaderResources(120, 1, &dynamic);
            return fixture.Draw(shader.Get(), mask, direct, env);
        };
        const auto off = draw(0, 0.25f, 0.04f, 1, dielectric.Get());
        Expect(Near(off, fixture.Draw(old.Get(), dielectric.Get(), 0.04f, 1)), "Unaffected material changed");
        const auto smooth = draw(1, 0.25f, 0.04f, 0, dielectric.Get());
        const auto rough = draw(1, 0.65f, 0.04f, 0, dielectric.Get());
        Expect(smooth[0] > rough[0] + 0.03f, "Clearcoat direct lobe did not respond to its roughness");
        const auto envSmooth = draw(1, 0.25f, 0, 1, dielectric.Get());
        const auto envRough = draw(1, 0.75f, 0, 1, dielectric.Get());
        Expect(envSmooth[0] > envRough[0] + 0.008f, "Clearcoat did not use its own environment mip");
        const auto dynamicCoat = draw(1, 0.25f, 0, 1, dielectric.Get(), probe.Get());
        Expect(dynamicCoat[2] > envSmooth[2] + 0.008f, "Clearcoat ignored captured probe radiance");
        fixture.ambientLevel = 0.4f;
        const auto uncoated = draw(0, 0.2f, 0, 0, dielectric.Get());
        const auto coated = draw(1, 0.2f, 0, 0, dielectric.Get());
        Expect(coated[0] < uncoated[0], "Clearcoat did not attenuate the underlying diffuse lobe");
        Expect(Near(draw(1, 0.25f, 0.04f, 1, legacy.Get()), draw(0, 0.25f, 0.04f, 1, legacy.Get())),
            "Clearcoat leaked into a legacy material");
        std::printf("Smooth/rough coat direct %.5f/%.5f, ambient specular %.5f/%.5f, captured blue %.5f -> %.5f\n",
            smooth[0], rough[0], envSmooth[0], envRough[0], envSmooth[2], dynamicCoat[2]);
    }

    void CheckDynamicProbe(const wchar_t* vertexShader, const wchar_t* pixelShader, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        auto& device = fixture.device;
        auto& context = fixture.context;
        ComPtr<ID3D11ComputeShader> capture, summarize, prefilter;
        Check(device->CreateComputeShader(dynamicProbeCapture, sizeof(dynamicProbeCapture), nullptr, &capture), "Create probe capture");
        Check(device->CreateComputeShader(dynamicProbeSummarize, sizeof(dynamicProbeSummarize), nullptr, &summarize),
            "Create probe lighting summary");
        Check(device->CreateComputeShader(dynamicProbePrefilter, sizeof(dynamicProbePrefilter), nullptr, &prefilter), "Create probe prefilter");

        const Color red{2.f, 0.25f, 0.125f, 1};
        const Color blue{0.125f, 0.25f, 2.f, 1};
        constexpr float depth = 0.75f;
        const auto firstColor = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, red.data(), sizeof(Color), 1);
        const auto nextColor = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, blue.data(), sizeof(Color), 1);
        const auto depthView = fixture.Texture(DXGI_FORMAT_R32_FLOAT, &depth, sizeof(depth), 1);
        D3D11_SAMPLER_DESC samplerDesc{};
        samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
        ComPtr<ID3D11SamplerState> sampler;
        Check(device->CreateSamplerState(&samplerDesc, &sampler), "Create probe sampler");
        context->CSSetSamplers(0, 1, sampler.GetAddressOf());

        constexpr UINT side = 32;
        struct TestCube {
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<ID3D11ShaderResourceView> srv;
            ComPtr<ID3D11UnorderedAccessView> uav;
        };
        const auto cube = [&](UINT size) {
            D3D11_TEXTURE2D_DESC desc{size, size, 1, 6, DXGI_FORMAT_R32G32B32A32_FLOAT,
                {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0,
                D3D11_RESOURCE_MISC_TEXTURECUBE};
            TestCube result;
            Check(device->CreateTexture2D(&desc, nullptr, &result.texture), "Create synthetic probe cube");
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = desc.Format;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            view.TextureCube.MipLevels = 1;
            Check(device->CreateShaderResourceView(result.texture.Get(), &view, &result.srv), "Create synthetic probe SRV");
            Check(device->CreateUnorderedAccessView(result.texture.Get(), nullptr, &result.uav), "Create synthetic probe UAV");
            return result;
        };
        const auto first = cube(side);
        const auto next = cube(side);
        const auto filtered = cube(1);
        constexpr UINT frameVectors = 48;
        auto frame = fixture.Buffer(frameVectors);
        auto parameters = fixture.Buffer(1);
        std::array<Color, frameVectors> frameData{};
        frameData[8] = {1, 0, 0, 0};
        frameData[9] = {0, 1, 0, 0};
        frameData[11] = {0, 0, 1, 0};
        frameData[38] = {0, 0, 0, 128};
        frameData[39] = {0, 0, 0, 1};
        frameData[43] = {1, 1, 1, 1};
        context->CSSetConstantBuffers(0, 1, parameters.GetAddressOf());
        context->CSSetConstantBuffers(1, 1, frame.GetAddressOf());
        const auto read = [&](const TestCube& input, UINT size, UINT face) {
            D3D11_TEXTURE2D_DESC desc{};
            input.texture->GetDesc(&desc);
            desc.ArraySize = 1;
            desc.BindFlags = desc.MiscFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> staging;
            Check(device->CreateTexture2D(&desc, nullptr, &staging), "Create synthetic probe readback");
            context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, input.texture.Get(), face, nullptr);
            D3D11_MAPPED_SUBRESOURCE map{};
            Check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "Read synthetic cube face");
            const auto* row = reinterpret_cast<const Color*>(static_cast<const char*>(map.pData) + map.RowPitch * (size / 2));
            const Color pixel = row[size / 2];
            context->Unmap(staging.Get(), 0);
            return pixel;
        };
        const auto captureFrame = [&](const TestCube& output, ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* prior) {
            const std::array<UINT, 4> data{prior == nullptr ? 1u : 0u, 0, 0, 0};
            context->UpdateSubresource(frame.Get(), 0, nullptr, frameData.data(), 0, 0);
            context->UpdateSubresource(parameters.Get(), 0, nullptr, data.data(), 0, 0);
            ID3D11ShaderResourceView* inputs[]{color, depthView.Get(), prior};
            context->CSSetShaderResources(0, 3, inputs);
            context->CSSetShader(capture.Get(), nullptr, 0);
            context->CSSetUnorderedAccessViews(0, 1, output.uav.GetAddressOf(), nullptr);
            context->Dispatch(side / 8, side / 8, 6);
            ID3D11UnorderedAccessView* none = nullptr;
            context->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
        };
        captureFrame(first, firstColor.Get(), nullptr);
        const auto forward = read(first, side, 4);
        Expect(Near(forward, {1, 0.125f, 0.0625f, 0.5f}), "Probe did not capture forward linear HDR radiance");
        Expect(Near(read(first, side, 5), {0, 0, 0, 0}), "Unseen probe face is not empty");
        frameData[11][2] = -1;
        captureFrame(next, nextColor.Get(), first.srv.Get());
        const auto retained = read(next, side, 4);
        const auto acquired = read(next, side, 5);
        Expect(Near(retained, {0.96f, 0.12f, 0.06f, 0.48f}), "Camera turn discarded visible probe history");
        Expect(Near(acquired, {0.0625f, 0.125f, 1, 0.5f}), "Camera turn did not acquire new direction");
        const Color roughness{0, 1, 0, 0};
        context->UpdateSubresource(parameters.Get(), 0, nullptr, roughness.data(), 0, 0);
        context->CSSetShader(prefilter.Get(), nullptr, 0);
        context->CSSetShaderResources(2, 1, next.srv.GetAddressOf());
        context->CSSetUnorderedAccessViews(0, 1, filtered.uav.GetAddressOf(), nullptr);
        context->Dispatch(1, 1, 6);
        ID3D11UnorderedAccessView* none = nullptr;
        context->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
        const auto rough = read(filtered, 1, 5);
        Expect(rough[2] > 0 && rough[2] < acquired[2] && rough[3] > 0 && rough[3] < acquired[3],
            "Roughness filtering did not blend visible and unseen directions");
        const D3D11_BUFFER_DESC lightingDesc{sizeof(Color), D3D11_USAGE_DEFAULT,
            D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS};
        ComPtr<ID3D11Buffer> lighting;
        Check(device->CreateBuffer(&lightingDesc, nullptr, &lighting), "Create probe lighting buffer");
        D3D11_SHADER_RESOURCE_VIEW_DESC lightingView{};
        lightingView.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        lightingView.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        lightingView.Buffer.NumElements = 1;
        ComPtr<ID3D11ShaderResourceView> lightingSrv;
        Check(device->CreateShaderResourceView(lighting.Get(), &lightingView, &lightingSrv), "Create probe lighting SRV");
        D3D11_UNORDERED_ACCESS_VIEW_DESC lightingUav{};
        lightingUav.Format = lightingView.Format;
        lightingUav.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        lightingUav.Buffer.NumElements = 1;
        ComPtr<ID3D11UnorderedAccessView> lightingOutput;
        Check(device->CreateUnorderedAccessView(lighting.Get(), &lightingUav, &lightingOutput),
            "Create probe lighting UAV");
        const auto infer = [&](ID3D11ShaderResourceView* source) {
            ID3D11ShaderResourceView* noLighting = nullptr;
            context->CSSetShaderResources(3, 1, &noLighting);
            context->CSSetShaderResources(2, 1, &source);
            context->CSSetShader(summarize.Get(), nullptr, 0);
            context->CSSetUnorderedAccessViews(1, 1, lightingOutput.GetAddressOf(), nullptr);
            context->Dispatch(1, 1, 1);
            context->CSSetUnorderedAccessViews(1, 1, &none, nullptr);
        };
        const auto filter = [&] {
            context->CSSetShader(prefilter.Get(), nullptr, 0);
            context->CSSetShaderResources(2, 1, next.srv.GetAddressOf());
            context->CSSetShaderResources(3, 1, lightingSrv.GetAddressOf());
            context->CSSetUnorderedAccessViews(0, 1, filtered.uav.GetAddressOf(), nullptr);
            context->Dispatch(1, 1, 6);
            context->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
        };
        const auto unfilled = read(filtered, 1, 0);
        infer(next.srv.Get());
        filter();
        const auto filled = read(filtered, 1, 0);
        Expect(filled[0] > unfilled[0] + 0.001f && filled[2] > unfilled[2] + 0.001f,
            "Broad unseen directions did not receive inferred red and blue lighting");
        Expect(filled[3] > unfilled[3] && filled[3] - unfilled[3] < 0.2f,
            "Inferred lighting consumed too much authored fallback");
        const Color sharpRoughness{0, 0.2f, 0, 0};
        context->UpdateSubresource(parameters.Get(), 0, nullptr, sharpRoughness.data(), 0, 0);
        filter();
        Expect(Near(read(filtered, 1, 0), {0, 0, 0, 0}),
            "Inferred lighting reached a sharp reflection outside the capture");
        frameData[38][3] = 32;
        captureFrame(first, firstColor.Get(), nullptr);
        Expect(Near(read(first, side, 5), {0, 0, 0, 0}), "Probe captured the nearby foreground");
        context->UpdateSubresource(parameters.Get(), 0, nullptr, roughness.data(), 0, 0);
        infer(first.srv.Get());
        filter();
        Expect(Near(read(filtered, 1, 0), unfilled), "Empty capture produced inferred light");
        const auto pixel = fixture.Shader(pixelShader);
        const auto metal = fixture.Mask(255, 65, 255, true);
        const auto draw = [&](ID3D11ShaderResourceView* probe, std::uint32_t flags) {
            fixture.Tune({0, 1, 0, 1}, {0, 1, 1, 1}, 0, 1, flags);
            context->PSSetShaderResources(120, 1, &probe);
            return fixture.Draw(pixel.Get(), metal.Get(), 0, 0.8f);
        };
        constexpr std::uint32_t dynamicProbe = 16384;
        const auto authored = draw(nullptr, 0);
        Expect(Near(authored, draw(first.srv.Get(), dynamicProbe)), "Unseen probe directions did not retain authored reflection");
        const auto reflected = draw(next.srv.Get(), dynamicProbe);
        Expect(reflected[0] > authored[0] + 0.01f, "Lighting shader did not consume captured red radiance");
        std::printf("Probe forward red %.3f, retained red %.3f, new blue %.3f, rough blue %.3f, unseen coverage %.3f -> %.3f\n",
            forward[0], retained[0], acquired[2], rough[2], unfilled[3], filled[3]);
    }

    float ReadIrradiance(Fixture& fixture, ID3D11ShaderResourceView* view, UINT face, UINT channel = 0)
    {
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 8;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        Check(fixture.device->CreateTexture2D(&desc, nullptr, &copy), "Create diffuse probe readback");
        fixture.context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, resource.Get(), face, nullptr);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        Check(fixture.context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Map diffuse probe");
        const auto* row = static_cast<const unsigned char*>(mapped.pData) + 4 * mapped.RowPitch;
        const auto half = reinterpret_cast<const std::uint16_t*>(row)[4 * 4 + channel];
        fixture.context->Unmap(copy.Get(), 0);
        const int exponent = (half >> 10) & 31;
        const float fraction = (half & 1023) / 1024.0f;
        return exponent == 0 ? std::ldexp(fraction, -14) : std::ldexp(1.0f + fraction, exponent - 15);
    }

    void CheckLegacyIrradiance(const wchar_t* vertexShader, const wchar_t* newShader, bool hardware)
    {
        Fixture fixture(vertexShader, hardware);
        const auto shader = fixture.Shader(newShader);
        const auto uniform = fixture.Cube(8, 0.05f, 1, 0.5f);
        const auto directional = fixture.Cube(8, 0.05f, 0.15f);
        auto* device = fixture.device.Get();
        auto* context = fixture.context.Get();
        context->CSSetShaderResources(0, 1, fixture.normal.GetAddressOf());
        const auto decoded = NativePbr::GetDiffuseIrradiance(context, device, uniform.Get(), true);
        Expect(decoded.Get() != nullptr, "Failed to convolve LDR cubemap");
        ComPtr<ID3D11ShaderResourceView> original;
        context->CSGetShaderResources(0, 1, &original);
        Expect(original.Get() == fixture.normal.Get(), "Convolution did not restore CS slot 0");
        const auto cached = NativePbr::GetDiffuseIrradiance(context, device, uniform.Get(), true);
        Expect(cached.Get() == decoded.Get(), "Convolved cubemap was not cached");
        const float linear = ReadIrradiance(fixture, decoded.Get(), 0, 3);
        Expect(std::abs(linear - 0.21404114f) < 0.001f, "LDR mip zero was not decoded before convolution");
        NativePbr::InvalidateDiffuseIrradiance(uniform.Get());
        Sleep(35);
        const auto refreshed = NativePbr::GetDiffuseIrradiance(context, device, uniform.Get(), true);
        Expect(refreshed && refreshed.Get() != decoded.Get(), "Convolution invalidation reused stale data");
        Sleep(35);
        const auto filtered = NativePbr::GetDiffuseIrradiance(context, device, directional.Get(), false);
        Expect(filtered.Get() != nullptr, "Failed linear cubemap convolution");
        const float bright = ReadIrradiance(fixture, filtered.Get(), 0);
        const float shaded = ReadIrradiance(fixture, filtered.Get(), 1);
        Expect(bright > 1.0f && bright <= 1.5f && shaded < 0.8f && shaded > 0.15f,
            "Diffuse convolution did not preserve direction and mix neighboring faces");
        Expect(std::abs(ReadIrradiance(fixture, filtered.Get(), 0, 3) -
            ReadIrradiance(fixture, filtered.Get(), 1, 3)) < 0.001f,
            "Diffuse directions used inconsistent exposure");
        const auto marker = fixture.Cube(1, 0);
        Expect(!NativePbr::GetDiffuseIrradiance(context, device, marker.Get(), true),
            "Placeholder cube was convolved");

        // The existing Wukong environment uses BC1. Two views of the same
        // compressed texels should converge to the same linear irradiance.
        const std::array<std::uint64_t, 4> blocks{0x8410, 0x8410, 0x8410, 0x8410};
        std::array<D3D11_SUBRESOURCE_DATA, 6> faces{};
        faces.fill({blocks.data(), 16, 32});
        D3D11_TEXTURE2D_DESC bc1Desc{};
        bc1Desc.Width = bc1Desc.Height = 8;
        bc1Desc.MipLevels = bc1Desc.SampleDesc.Count = 1;
        bc1Desc.ArraySize = 6;
        bc1Desc.Format = DXGI_FORMAT_BC1_TYPELESS;
        bc1Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bc1Desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
        ComPtr<ID3D11Texture2D> compressed;
        Check(device->CreateTexture2D(&bc1Desc, faces.data(), &compressed), "Create BC1 irradiance source");
        const auto convolveBc1 = [&](DXGI_FORMAT format, bool softwareDecode) {
            D3D11_SHADER_RESOURCE_VIEW_DESC cubeDesc{};
            cubeDesc.Format = format;
            cubeDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            cubeDesc.TextureCube.MipLevels = 1;
            ComPtr<ID3D11ShaderResourceView> cube;
            Check(device->CreateShaderResourceView(compressed.Get(), &cubeDesc, &cube), "Create BC1 cube view");
            Sleep(35);
            const auto irradiance = NativePbr::GetDiffuseIrradiance(context, device, cube.Get(), softwareDecode);
            Expect(irradiance.Get() != nullptr, "Failed to convolve BC1");
            return ReadIrradiance(fixture, irradiance.Get(), 0, 3);
        };
        const float bc1Linear = convolveBc1(DXGI_FORMAT_BC1_UNORM, true);
        const float bc1Srgb = convolveBc1(DXGI_FORMAT_BC1_UNORM_SRGB, false);
        Expect(bc1Linear > 0.15f && std::abs(bc1Linear - bc1Srgb) < 0.003f,
            "Compressed cubemap transfer functions produced different irradiance");

        using Word = std::array<UINT, 4>;
        const std::array parameters{Word{0x4E504252, 0, 8192 | 1024, 0},
            std::bit_cast<Word>(Color{0, 0, 0, 1}), std::bit_cast<Word>(Color{0, 1, 1, 1})};
        const D3D11_BUFFER_DESC desc{sizeof(parameters), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
        const D3D11_SUBRESOURCE_DATA data{parameters.data(), 0, 0};
        ComPtr<ID3D11Buffer> state;
        Check(device->CreateBuffer(&desc, &data, &state), "Create legacy diffuse state");
        D3D11_SHADER_RESOURCE_VIEW_DESC stateDesc{};
        stateDesc.Format = DXGI_FORMAT_R32G32B32A32_UINT;
        stateDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        stateDesc.Buffer.NumElements = static_cast<UINT>(parameters.size());
        ComPtr<ID3D11ShaderResourceView> stateView;
        Check(device->CreateShaderResourceView(state.Get(), &stateDesc, &stateView), "View legacy diffuse state");
        context->PSSetShaderResources(122, 1, stateView.GetAddressOf());
        context->PSSetShaderResources(121, 1, decoded.GetAddressOf());
        const auto dielectric = fixture.Mask(255, 160, 0, true);
        const auto occluded = fixture.Mask(0, 160, 0, true);
        const auto metal = fixture.Mask(255, 160, 255, true);
        fixture.ambientLevel = 0.3f;
        const auto lit = fixture.Draw(shader.Get(), dielectric.Get(), 0, 1);
        const auto fallback = fixture.Draw(shader.Get(), dielectric.Get(), 0, 0);
        Expect(Near(lit, fallback) && Near(fixture.Draw(shader.Get(), occluded.Get(), 0, 1), {0,0,0,1}) &&
            Near(fixture.Draw(shader.Get(), metal.Get(), 0, 1), {0,0,0,1}),
            "Legacy diffuse changed neutral room luminance or leaked through AO or metalness");
        context->PSSetShaderResources(121, 1, filtered.GetAddressOf());
        Expect(!Near(fixture.Draw(shader.Get(), dielectric.Get(), 0, 1), fallback),
            "Exposure matching flattened directionality in a grayscale cubemap");
        Sleep(35);
        const auto warm = fixture.Cube(8, 0, 1, 1, {1, 0.35f, 0.15f, 1});
        const auto warmIrradiance = NativePbr::GetDiffuseIrradiance(context, device, warm.Get(), false);
        Expect(warmIrradiance.Get() != nullptr, "Failed warm cubemap convolution");
        context->PSSetShaderResources(121, 1, warmIrradiance.GetAddressOf());
        const auto warmLit = fixture.Draw(shader.Get(), dielectric.Get(), 0, 1);
        Expect(warmLit[0] > fallback[0] && warmLit[2] < fallback[2],
            "Legacy irradiance was not applied to the dielectric pixel");
        fixture.ambientLevel = 0;
        Expect(Near(fixture.Draw(shader.Get(), dielectric.Get(), 0, 1), {0,0,0,1}),
            "Legacy diffuse lit a fully dark room");
        const auto checkRestore = [&](UINT changedSlot) {
            context->PSSetShaderResources(121, 1, decoded.GetAddressOf());
            context->PSSetShaderResources(122, 1, stateView.GetAddressOf());
            Expect(NativePbr::BindNamedMask(context, dielectric.Get(), NativePbr::MaskLayout::orm,
                false, filtered.Get()), "Failed to bind irradiance and state together");
            if (changedSlot) context->PSSetShaderResources(changedSlot, 1, warmIrradiance.GetAddressOf());
            NativePbr::RestoreNamedMask();
            ComPtr<ID3D11ShaderResourceView> probe, material;
            context->PSGetShaderResources(121, 1, &probe);
            context->PSGetShaderResources(122, 1, &material);
            Expect(probe.Get() == (changedSlot == 121 ? warmIrradiance.Get() : decoded.Get()) &&
                material.Get() == (changedSlot == 122 ? warmIrradiance.Get() : stateView.Get()),
                "Paired restore overwrote externally changed resources");
        };
        checkRestore(0);
        checkRestore(121);
        checkRestore(122);
        std::printf("LDR decode %.5f, diffuse irradiance +X %.5f, -X %.5f, cache and dark-room checks passed\n",
            linear, bright, shaded);
        std::printf("BC1 UNORM to linear %.5f, BC1 hardware sRGB %.5f\n", bc1Linear, bc1Srgb);
    }

    void CheckLightingColor(const wchar_t* vertexShader, const wchar_t* oldShader, const wchar_t* newShader,
        bool hardware, bool equivalent, bool reflectionRevision, bool iblRevision)
    {
        Fixture fixture(vertexShader, hardware);
        const auto baseline = fixture.Shader(oldShader);
        const auto updated = fixture.Shader(newShader);
        const auto metal = fixture.Mask(255, 255, 255, true);
        const auto legacy = fixture.Mask(255, 80, 255, false);
        fixture.environment = fixture.Cube(2, 0.5f);

        fixture.environment.Reset();
        fixture.ambientLevel = 0.35f;
        const auto emptyCube = fixture.Draw(baseline.Get(), metal.Get(), 0, 1);
        const auto sceneField = fixture.Draw(updated.Get(), metal.Get(), 0, 1);
        Expect(sceneField[0] > 0.05f && Near(fixture.Draw(updated.Get(), metal.Get(), 0, 0),
            {0,0,0,1}), "Missing-cube fallback did not follow local light or scale");
        std::printf("No cubemap, metal red %.5f -> %.5f\n", emptyCube[0], sceneField[0]);
        fixture.environment = fixture.Cube(1, 0.0f);
        const auto markerFallback = fixture.Draw(updated.Get(), metal.Get(), 0, 1);
        Expect(Near(markerFallback, sceneField), "An ENB marker suppressed the ambient reflection");
        std::printf("1x1 marker, metal red %.5f -> %.5f\n",
            fixture.Draw(baseline.Get(), metal.Get(), 0, 1)[0], markerFallback[0]);
        fixture.ambientLevel = 0.f;
        fixture.sunDirection = {0.8660254f, 0, 0.5f, 0};
        const auto roughMetal = fixture.Mask(255, 180, 255, true);
        const auto oldOffHighlight = fixture.Draw(baseline.Get(), roughMetal.Get(), 1, 0);
        const auto newOffHighlight = fixture.Draw(updated.Get(), roughMetal.Get(), 1, 0);
        Expect(Near(newOffHighlight, oldOffHighlight), "A unit normal changed the off-highlight response");
        std::printf("Rough metal off highlight, red %.5f -> %.5f\n", oldOffHighlight[0], newOffHighlight[0]);
        fixture.sunDirection = {0.6f, 0, 0.8f, 0};
        fixture.ambientLevel = 0.35f;
        const auto partialDiffuseAo = fixture.Mask(128, 160, 0, true);
        const auto unoccludedDiffuse = fixture.Mask(255, 160, 0, true);
        const auto oldDiffuse = fixture.Draw(baseline.Get(), partialDiffuseAo.Get(), 0, 0);
        const auto newDiffuse = fixture.Draw(updated.Get(), partialDiffuseAo.Get(), 0, 0);
        const auto openDiffuse = fixture.Draw(updated.Get(), unoccludedDiffuse.Get(), 0, 0);
        Expect(Near(newDiffuse, oldDiffuse) && newDiffuse[0] > openDiffuse[0] * (128.0f / 255.0f) &&
            newDiffuse[0] < openDiffuse[0],
            "Multibounce AO did not retain both diffuse bounce and crevice shading");
        std::printf("Partially occluded diffuse red %.5f -> %.5f (open %.5f)\n",
            oldDiffuse[0], newDiffuse[0], openDiffuse[0]);
        const auto unitNormal = fixture.normal;
        const Color filteredNormal{0.5f, 0.5f, 0.925f, 0.5f};
        fixture.normal = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &filteredNormal, sizeof(filteredNormal), 1);
        fixture.sunDirection = {0.f, 0.f, 1.f, 0.f};
        const auto smoothMetal = fixture.Mask(255, 45, 255, true);
        const auto oldPeak = fixture.Draw(baseline.Get(), smoothMetal.Get(), 0.025f, 0);
        const auto newPeak = fixture.Draw(updated.Get(), smoothMetal.Get(), 0.025f, 0);
        Expect(newPeak[0] > 0 && (equivalent ? Near(oldPeak, newPeak) : newPeak[0] < oldPeak[0] * 0.5f),
            "Averaged normal did not suppress the undersampled specular peak");
        std::printf("Filtered normal peak red %.5f -> %.5f\n", oldPeak[0], newPeak[0]);
        fixture.normal = unitNormal;
        fixture.sunDirection = {0.6f, 0, 0.8f, 0};
        fixture.environment = fixture.Cube(2, 0.5f);
        fixture.ambientLevel = 0.f;
        const auto unclipped = fixture.Draw(updated.Get(), metal.Get(), 0, 1);
        Expect(Near(unclipped, fixture.Draw(baseline.Get(), metal.Get(), 0, 1)),
            "Linear cubemap changed below the output ceiling");
        fixture.environment = fixture.Cube(1, 0.5f);
        Expect(Near(unclipped, fixture.Draw(updated.Get(), metal.Get(), 0, 1)),
            "An authored constant-color cube was treated as a marker");
        fixture.environment = fixture.Cube(2, 0.5f);
        D3D11_BUFFER_DESC stateDesc{};
        stateDesc.ByteWidth = 4 * sizeof(UINT);
        stateDesc.Usage = D3D11_USAGE_IMMUTABLE;
        stateDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        viewDesc.Format = DXGI_FORMAT_R32G32B32A32_UINT;
        viewDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        viewDesc.Buffer.NumElements = 1;
        const auto bindState = [&](UINT flags, bool reflectionEnabled = true) {
            using Word = std::array<UINT, 4>;
            const std::array parameters{Word{0x4E504252, 0, flags | (reflectionEnabled ? 0u : 1024u), 0},
                std::bit_cast<Word>(Color{0, reflectionEnabled ? 1.f : 0.f, 0, 1}),
                std::bit_cast<Word>(Color{0, 1, 1, 1})};
            auto desc = stateDesc;
            desc.ByteWidth = sizeof(parameters);
            auto viewDescription = viewDesc;
            viewDescription.Buffer.NumElements = static_cast<UINT>(parameters.size());
            const D3D11_SUBRESOURCE_DATA stateData{parameters.data(), 0, 0};
            ComPtr<ID3D11Buffer> state;
            Check(fixture.device->CreateBuffer(&desc, &stateData, &state), "Create PBR state buffer");
            ComPtr<ID3D11ShaderResourceView> stateView;
            Check(fixture.device->CreateShaderResourceView(state.Get(), &viewDescription, &stateView), "Create PBR state view");
            fixture.context->PSSetShaderResources(122, 1, stateView.GetAddressOf());
        };
        fixture.ambientLevel = 0.35f;
        bindState(512);
        const auto engineDefaultCube = fixture.Draw(updated.Get(), metal.Get(), 0, 1);
        Expect(Near(engineDefaultCube, sceneField), "Skyrim's default cube suppressed the scene reflection");
        Expect(Near(fixture.Draw(updated.Get(), metal.Get(), 0, 0), {0,0,0,1}),
            "Scene reflection with Skyrim's default cube ignored the material scale");
        std::printf("Bound engine-default cube, metal red %.5f\n", engineDefaultCube[0]);
        fixture.ambientLevel = 0.f;
        bindState(128);
        const auto decoded = fixture.Draw(baseline.Get(), metal.Get(), 0, 1);
        fixture.ambientLevel = 0.35f;
        const auto localReflection = fixture.Draw(updated.Get(), metal.Get(), 0, 1);
        Expect(Near(localReflection, sceneField) && localReflection[0] > decoded[0],
            "A rough legacy reflection did not respond to scene lighting");
        std::printf("Rough legacy reflection with local ambient red %.5f -> %.5f\n", decoded[0], localReflection[0]);
        fixture.ambientLevel = 0.01f;
        const auto oldNight = fixture.Draw(baseline.Get(), smoothMetal.Get(), 0, 1);
        const auto newNight = fixture.Draw(updated.Get(), smoothMetal.Get(), 0, 1);
        Expect(newNight[0] > 0 && (reflectionRevision ? newNight[0] < 0.1f :
            equivalent ? Near(oldNight, newNight) : newNight[0] < oldNight[0] * 0.2f),
            "Legacy cubemap remained bright under faint local ambient");
        std::printf("Dim ambient and bright static cube red %.5f -> %.5f\n", oldNight[0], newNight[0]);
        if (reflectionRevision) {
            fixture.ambientLevel = 0.08f;
            const auto midMetal = fixture.Mask(255, 110, 255, true);
            const auto oldMid = fixture.Draw(baseline.Get(), midMetal.Get(), 0, 1);
            const auto newMid = fixture.Draw(updated.Get(), midMetal.Get(), 0, 1);
            Expect(newMid[0] > oldMid[0] + 0.005f,
                "Mid-rough metal lost too much of the brighter authored cubemap");
            std::printf("Mid-rough LDR metal red %.5f -> %.5f\n", oldMid[0], newMid[0]);
            fixture.ambientLevel = 0.01f;
        }
        if (equivalent) {
            const auto directOnly = fixture.Draw(updated.Get(), roughMetal.Get(), 0.8f, 0);
            const auto oldLit = fixture.Draw(baseline.Get(), roughMetal.Get(), 0.8f, 1);
            const auto newLit = fixture.Draw(updated.Get(), roughMetal.Get(), 0.8f, 1);
            Expect(Near(directOnly, fixture.Draw(baseline.Get(), roughMetal.Get(), 0.8f, 0)),
                "Local reflection changed the direct-only material");
            const bool compareAgainstOld = !reflectionRevision && !iblRevision;
            Expect(newLit[0] > directOnly[0] + 0.01f && (!compareAgainstOld || Near(newLit, oldLit)),
                "Legacy reflection changed or stopped responding to local illumination");
            std::printf("Dim ambient and local light, rough metal red %.5f -> %.5f\n", oldLit[0], newLit[0]);
            auto prior = fixture.Draw(updated.Get(), roughMetal.Get(), 0, 1);
            for (float intensity : {0.125f, 0.5f, 1.f, 4.f, 16.f}) {
                const auto next = fixture.Draw(updated.Get(), roughMetal.Get(), intensity, 1);
                for (unsigned channel = 0; channel < 3; ++channel)
                    Expect(next[channel] >= prior[channel], "Higher local light darkened the reflection");
                prior = next;
            }
            fixture.ambientLevel = 0.35f;
            const auto oldRoom = fixture.Draw(baseline.Get(), roughMetal.Get(), 0, 1, false, false, 1, 1.0f);
            const auto newRoom = fixture.Draw(updated.Get(), roughMetal.Get(), 0, 1, false, false, 1, 1.0f);
            const auto roomWithoutPointLight = fixture.Draw(updated.Get(), roughMetal.Get(), 0, 1);
            Expect(newRoom[0] > roomWithoutPointLight[0] + 0.01f && (!compareAgainstOld || Near(newRoom, oldRoom)),
                "Legacy reflection changed or stopped responding in a lit room");
            std::printf("Lit room with nearby point light, rough metal red %.5f -> %.5f\n", oldRoom[0], newRoom[0]);
        }
        fixture.ambientLevel = 0.f;
        Expect(Near(fixture.Draw(updated.Get(), smoothMetal.Get(), 0, 1), {0,0,0,1}),
            "An unlit legacy cubemap leaked reflection");
        ID3D11ShaderResourceView* noState = nullptr;
        fixture.context->PSSetShaderResources(122, 1, &noState);
        fixture.environment = fixture.Cube(2, 0.21404114f);
        Expect(equivalent || Near(decoded, fixture.Draw(updated.Get(), metal.Get(), 0, 1)),
            "Encoded LDR radiance did not match its linear equivalent");

        fixture.environment = fixture.Cube(2, 0.5f);
        bindState(256);
        const auto encode = [](float linear) {
            return linear < 0.0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        };
        const auto encoded = fixture.Draw(updated.Get(), metal.Get(), 0, 1);
        Expect(Near(encoded, {encode(unclipped[0]), encode(unclipped[1]), encode(unclipped[2]), 1}),
            "Legacy surface output did not pick up the scene transfer");
        const auto hdr = fixture.Draw(updated.Get(), metal.Get(), 0, 8);
        Expect(hdr[0] > 1.0f, "Legacy scene transfer lost over-white highlights");
        fixture.context->PSSetShaderResources(122, 1, &noState);
        constexpr float ceiling = 0.1f;
        fixture.SetLightingClamps(ceiling, ceiling);
        const auto clipped = fixture.Draw(baseline.Get(), metal.Get(), 0, 1);
        const auto limited = fixture.Draw(updated.Get(), metal.Get(), 0, 1);
        Expect(Near(limited, {std::min(ceiling, unclipped[0]), std::min(ceiling, unclipped[1]),
            std::min(ceiling, unclipped[2]), 1}), "Final scene ceiling was not applied per channel");
        bindState(256);
        fixture.SetLightingClamps(0.04f, 8);
        const auto mixed = fixture.Mask(255, 160, 80, true);
        Color prev{};
        for (float light : {0.f, 0.125f, 0.25f, 0.5f, 1.f, 2.f, 4.f, 8.f, 16.f}) {
            const auto old = fixture.Draw(baseline.Get(), mixed.Get(), light, 1);
            const auto next = fixture.Draw(updated.Get(), mixed.Get(), light, 1);
            if (equivalent) Expect(Near(old, next), "Direction light changed with the new direct-light units");
            std::printf("light %5.3f old %.5f %.5f %.5f new %.5f %.5f %.5f\n",
                light, old[0], old[1], old[2], next[0], next[1], next[2]);
            for (unsigned ch = 0; ch < 3; ++ch)
                Expect(std::isfinite(next[ch]) && next[ch] + 0.00001f >= prev[ch], "More light darkened a channel");
            prev = next;
        }
        const auto mro = fixture.Mask(80, 160, 255, false);
        prev = {};
        for (float light : {0.f, 0.125f, 0.25f, 0.5f, 1.f, 2.f, 4.f, 8.f, 16.f}) {
            Expect(NativePbr::BindNamedMask(fixture.context.Get(), mro.Get(),
                NativePbr::MaskLayoutFromPath("probe_mro.dds"), true), "Named MRO was not bound");
            const auto next = fixture.Draw(updated.Get(), nullptr, 0, 1, false, false, 1, light);
            if (equivalent) {
                const auto old = fixture.Draw(baseline.Get(), nullptr, 0, 1, false, false, 1, light);
                Expect(Near(old, next), "Named MRO point light changed with the new direct-light units");
            }
            NativePbr::RestoreNamedMask();
            std::printf("named MRO point light %5.3f RGB %.5f %.5f %.5f\n", light, next[0], next[1], next[2]);
            for (unsigned ch = 0; ch < 3; ++ch)
                Expect(std::isfinite(next[ch]) && next[ch] + 0.00001f >= prev[ch],
                    "More point light darkened a named MRO channel");
            if (light == 16.f)
                Expect(next[0] > prev[0] + 0.01f, "Named MRO did not respond to the point light");
            prev = next;
        }
        fixture.context->PSSetShaderResources(122, 1, &noState);
        Expect(Near(fixture.Draw(baseline.Get(), legacy.Get(), 1, 1),
            fixture.Draw(updated.Get(), legacy.Get(), 1, 1)), "Legacy material pixel changed");
        if (iblRevision) {
            const auto dielectric = fixture.Mask(255, 160, 0, true);
            const auto occluded = fixture.Mask(0, 160, 0, true);
            fixture.SetLightingClamps(4, 4);
            fixture.ambientLevel = 0.5f;
            bindState(0, false);
            const auto reference = fixture.Draw(baseline.Get(), dielectric.Get(), 0, 1);
            fixture.ambientLevel = 0.05f;
            fixture.environment = fixture.Cube(2, 0.5f);
            bindState(4096, false);
            const auto bakedDiffuse = fixture.Draw(updated.Get(), dielectric.Get(), 0, 1);
            const auto mixedDiffuse = fixture.Draw(updated.Get(), dielectric.Get(), 0, 0.5f);
            const auto fallback = fixture.Draw(updated.Get(), dielectric.Get(), 0, 0);
            Expect(Near(reference, bakedDiffuse) &&
                std::abs(mixedDiffuse[0] - 0.5f * (bakedDiffuse[0] + fallback[0])) < 0.0005f,
                "Baked diffuse irradiance did not replace the correct share of Skyrim ambient");
            Expect(Near(fixture.Draw(updated.Get(), occluded.Get(), 0, 1), {0,0,0,1}) &&
                Near(fixture.Draw(updated.Get(), metal.Get(), 0, 1), {0,0,0,1}),
                "Baked diffuse irradiance leaked into a fully occluded or metallic surface");
            fixture.environment = fixture.Cube(1, 0.8f);
            bindState(0, false);
            Expect(Near(fixture.Draw(updated.Get(), dielectric.Get(), 0, 1), fallback),
                "An untagged cube was used as prefiltered diffuse irradiance");
            fixture.environment = fixture.Cube(2, 0.5f);
            fixture.context->PSSetShaderResources(125, 1, fixture.environment.GetAddressOf());
            fixture.environment.Reset();
            bindState(4096 | 8, false);
            Expect(Near(bakedDiffuse, fixture.Draw(updated.Get(), dielectric.Get(), 0, 1)),
                "Live cube did not provide diffuse irradiance");
            fixture.context->PSSetShaderResources(125, 1, &noState);
            fixture.ambientLevel = 0.09f;
            fixture.environment = fixture.Cube(1, 0.5f);
            bindState(128);
            const auto softwareDecoded = fixture.Draw(updated.Get(), smoothMetal.Get(), 0, 1);
            fixture.environment = fixture.Cube(1, 0.21404114f);
            bindState(2048);
            Expect(Near(softwareDecoded, fixture.Draw(updated.Get(), smoothMetal.Get(), 0, 1)),
                "Hardware-decoded LDR cube did not match the software-decoded legacy path");
            std::printf("Diffuse irradiance red: ambient %.5f, mixed %.5f, baked %.5f\n",
                fallback[0], mixedDiffuse[0], bakedDiffuse[0]);
            fixture.environment = fixture.Cube(2, 0.5f);
        }
        // Model the LDR cube and legacy scene encoding used by the ENB outfit.
        bindState(128 | 256);
        fixture.ambientLevel = 0.2f;
        fixture.SetLightingClamps(2, 4);
        const auto measure = [&](int lights, bool reflectionEnabled, bool legacyDiffuse = false) {
            std::array<double, 7> before{}, after{};
            for (size_t i = 0; i < before.size(); ++i) {
                if ((i & 1) == 0) before[i] = fixture.Batch(baseline.Get(), mixed.Get(), lights);
                after[i] = fixture.Batch(updated.Get(), mixed.Get(), lights);
                if (i & 1) before[i] = fixture.Batch(baseline.Get(), mixed.Get(), lights);
            }
            std::sort(before.begin(), before.end());
            std::sort(after.begin(), after.end());
            std::printf("200 draws, %d point lights, reflection %s%s, median GPU ms %.3f -> %.3f\n",
                lights, reflectionEnabled ? "on" : "off", legacyDiffuse ? ", legacy diffuse on" : "", before[3], after[3]);
        };
        measure(0, true);
        measure(4, true);
        if (iblRevision) {
            const auto probe = fixture.Cube(1, 1.0f);
            fixture.context->PSSetShaderResources(121, 1, probe.GetAddressOf());
            bindState(128 | 256 | 8192);
            measure(4, true, true);
        }
        if (reflectionRevision) {
            bindState(128 | 256, false);
            Expect(Near(fixture.Draw(baseline.Get(), mixed.Get(), 1, 1, false, false, 4),
                fixture.Draw(updated.Get(), mixed.Get(), 1, 1, false, false, 4)),
                "Skipping disabled reflection changed the direct light response");
            measure(4, false);
        }
        std::printf("Linear cubemap unchanged. LDR metal red: %.6f -> %.6f. Legacy scene red: %.6f.\n",
            unclipped[0], decoded[0], encoded[0]);
        std::printf("Over-ceiling metal RGB: %.6f %.6f %.6f -> %.6f %.6f %.6f. Legacy pixel unchanged.\n",
            clipped[0], clipped[1], clipped[2], limited[0], limited[1], limited[2]);
    }
}

int wmain(int argc, wchar_t** argv)
{
    if ((argc == 4 || argc == 5) && std::wcscmp(argv[1], L"--dynamic-probe") == 0) {
        try {
            CheckDynamicProbe(argv[2], argv[3], argc == 5);
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    if ((argc == 4 || argc == 5) && std::wcscmp(argv[1], L"--legacy-diffuse") == 0) {
        try {
            CheckLegacyIrradiance(argv[2], argv[3], argc == 5);
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    const bool microShadows = argc >= 2 && std::wcscmp(argv[1], L"--micro-shadows") == 0;
    if ((argc == 4 || argc == 5) && std::wcscmp(argv[1], L"--coat-textures") == 0) {
        try {
            CheckCoatTextures(argv[2], argv[3], argc == 5);
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    if ((argc == 4 || argc == 5) && std::wcscmp(argv[1], L"--environment-effects") == 0) {
        try {
            CheckEnvironmentEffects(argv[2], argv[3], argc == 5);
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    const bool advanced = argc >= 2 && std::wcscmp(argv[1], L"--advanced-materials") == 0;
    const bool clearcoat = argc >= 2 && std::wcscmp(argv[1], L"--clearcoat") == 0;
    const bool probeDiffuse = argc >= 2 && std::wcscmp(argv[1], L"--probe-diffuse") == 0;
    const bool basicProbe = argc >= 2 && std::wcscmp(argv[1], L"--basic-probe") == 0;
    const bool surfaceLayers = argc >= 2 && std::wcscmp(argv[1], L"--surface-layers") == 0;
    const bool vertexAO = argc >= 2 && std::wcscmp(argv[1], L"--vertex-ao") == 0;
    if ((argc == 5 || argc == 6) && (advanced || clearcoat || probeDiffuse || basicProbe || surfaceLayers || microShadows || vertexAO || std::wcscmp(argv[1], L"--menu-tuning") == 0)) {
        try {
            auto check = CheckMenuTuning;
            if (microShadows) check = CheckMicroShadows;
            if (vertexAO) check = CheckVertexAO;
            if (surfaceLayers) check = CheckSurfaceLayers;
            if (probeDiffuse || basicProbe) {
                CheckProbeDiffuse(argv[2], argv[3], argv[4], argc == 6, basicProbe);
                return 0;
            }
            if (clearcoat) check = CheckClearcoat;
            if (advanced) check = CheckAdvancedMaterials;
            check(argv[2], argv[3], argv[4], argc == 6);
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    const bool reflectionRevision = argc >= 2 && std::wcscmp(argv[1], L"--reflection-revision") == 0;
    const bool iblRevision = argc >= 2 && std::wcscmp(argv[1], L"--ibl-revision") == 0;
    const bool equivalent = reflectionRevision || iblRevision ||
        (argc >= 2 && std::wcscmp(argv[1], L"--lighting-equivalent") == 0);
    if ((argc == 5 || argc == 6) && (equivalent || std::wcscmp(argv[1], L"--lighting-color") == 0)) {
        try {
            CheckLightingColor(argv[2], argv[3], argv[4], argc == 6, equivalent, reflectionRevision, iblRevision);
            return 0;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    if (argc != 6 && argc != 7) return 2;
    try {
        Fixture fixture(argv[1], argc == 7);
        const auto baseline = fixture.Shader(argv[2]);
        const auto updated = fixture.Shader(argv[3]);
        const auto alphaTest = fixture.Shader(argv[4]);
        const auto baselineAlphaTest = fixture.Shader(argv[5]);
        const auto legacy = fixture.Mask(255, 80, 255, false);
        const auto shortMask = fixture.Mask(255, 80, 255, true, true);
        const auto smooth = fixture.Mask(255, 30, 255, true);
        const auto rough = fixture.Mask(255, 240, 255, true);
        const auto occluded = fixture.Mask(0, 30, 255, true);
        const auto partialAo = fixture.Mask(128, 30, 255, true);
        const auto dielectric = fixture.Mask(255, 30, 0, true);
        const auto unmarkedOrm = fixture.Mask(128, 30, 255, false);
        const auto unmarkedMro = fixture.Mask(255, 30, 128, false);
        const auto srgbMro = fixture.Mask(255, 30, 128, false, false, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
        const auto bc1Mro = fixture.CompressedMroMask();
        const auto plainBc1Color = fixture.Mask(255, 65, 66, false);
        Expect(NativePbr::MaskLayoutFromPath(R"(textures\armor\armor_orm.dds.bak)") == NativePbr::MaskLayout::none,
            "Non-DDS backup matched a suffix");
        Expect(NativePbr::MaskLayoutFromPath(R"(textures\armor_orm\mask.dds)") == NativePbr::MaskLayout::none,
            "Parent directory matched a suffix");
        const auto markedReference = fixture.Draw(updated.Get(), partialAo.Get(), 0, 1);
        const auto namedWithoutLegacy = fixture.DrawNamed(updated.Get(), unmarkedMro.Get(),
            R"(textures\armor\piece_mro.dds)", false);
        Expect(Near(markedReference, namedWithoutLegacy),
            "Named MRO must use its own texture even when the legacy slot and flag are unset");
        const auto encodedBase = fixture.albedo;
        const auto decodedInShader = fixture.DrawNamed(updated.Get(), unmarkedMro.Get(),
            R"(textures\armor\piece_mro.dds)", true, true);
        const Color linearBase{0.5225216f, 0.0396819f, 0.0048963f, 1.0f};
        fixture.albedo = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &linearBase, sizeof(linearBase), 1);
        Expect(Near(decodedInShader, fixture.DrawNamed(updated.Get(), unmarkedMro.Get(),
            R"(textures\armor\piece_mro.dds)")), "Manual sRGB base decode did not match a linear base sample");
        fixture.albedo = encodedBase;
        std::printf("Named MRO with legacy t5 absent, red: %.5f. sRGB base red: %.5f -> %.5f.\n",
            namedWithoutLegacy[0], markedReference[0], decodedInShader[0]);
        Expect(Near(markedReference, fixture.DrawNamed(updated.Get(), unmarkedOrm.Get(), R"(textures\armor\piece_orm.dds)")),
            "Unmarked ORM was not equivalent to marked ORM");
        Expect(Near(markedReference, fixture.DrawNamed(updated.Get(), unmarkedMro.Get(), R"(textures\armor\PIECE_MRO.DDS)")),
            "Unmarked MRO did not swap red and blue");
        Expect(Near(markedReference, fixture.DrawNamed(updated.Get(), srgbMro.Get(), R"(textures\armor\srgb_mro.dds)")),
            "Typed sRGB DDS did not use linear material values");
        Expect(Near(markedReference, fixture.DrawNamed(updated.Get(), srgbMro.Get(), R"(textures\armor\srgb_mro.dds)")),
            "Cached linear texture view changed output");
        Expect(Near(fixture.DrawNamed(updated.Get(), plainBc1Color.Get(), R"(textures\armor\plain_mro.dds)"),
            fixture.DrawNamed(updated.Get(), bc1Mro.Get(), R"(textures\armor\bc1_mro.dds)"), 0.004f),
            "Compressed sRGB mask lost its channel values or selected mip");
        Expect(!Near(markedReference, fixture.Draw(updated.Get(), unmarkedOrm.Get(), 0, 1)),
            "Unmarked ORM stayed enabled after the named binding was restored");
        const auto noHeight = fixture.Draw(updated.Get(), legacy.Get(), 1, 1);
        Expect(Near(noHeight, fixture.Draw(baseline.Get(), legacy.Get(), 1, 1)), "Legacy path changed");
        Expect(Near(noHeight, fixture.Draw(updated.Get(), shortMask.Get(), 1, 1)), "Short mask matched marker");

        const auto polished = fixture.Draw(updated.Get(), smooth.Get(), 0, 1);
        const auto oldPolished = fixture.Draw(baseline.Get(), smooth.Get(), 0, 1);
        Expect(Near(polished, oldPolished), "On-axis polished reflection changed");
        const auto flatNormal = fixture.normal;
        const Color tiltedNormal{0.9f, 0.5f, 0.8f, 0.5f};
        fixture.normal = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &tiltedNormal, sizeof(tiltedNormal), 1);
        const auto oldHorizon = fixture.Draw(baseline.Get(), smooth.Get(), 0, 1);
        const auto newHorizon = fixture.Draw(updated.Get(), smooth.Get(), 0, 1);
        Expect(oldHorizon[0] > 0.05f && Near(oldHorizon, newHorizon), "The existing horizon fade was not preserved");
        const auto defaultSun = fixture.sunDirection;
        fixture.sunDirection = {0.98f, 0, -0.2f, 0};
        const auto oldLeak = fixture.Draw(baseline.Get(), rough.Get(), 1, 0);
        const auto newLeak = fixture.Draw(updated.Get(), rough.Get(), 1, 0);
        Expect(oldLeak[0] > 0.02f && Near(newLeak, {0,0,0,1}), "Direct light leaked under the mesh horizon");
        fixture.sunDirection = {1, 0, 0.1f, 0};
        const auto oldGrazing = fixture.Draw(baseline.Get(), dielectric.Get(), 1, 0);
        const auto newGrazing = fixture.Draw(updated.Get(), dielectric.Get(), 1, 0);
        Expect(newGrazing[0] > 0.005f && newGrazing[0] / 3.141593f < oldGrazing[0] * 0.5f,
            "The shadow terminator did not soften the grazing diffuse light");
        fixture.sunDirection = defaultSun;
        fixture.normal = flatNormal;
        const auto matte = fixture.Draw(updated.Get(), rough.Get(), 0, 1);
        Expect(polished[0] > matte[0] * 1.35f && matte[0] > 0.02f, "Roughness did not alter the environment response");
        const auto nonmetal = fixture.Draw(updated.Get(), dielectric.Get(), 0, 1);
        Expect(std::abs(nonmetal[0] - nonmetal[2]) < 0.001f && polished[0] > polished[2] * 2,
            "Metallic tint and dielectric reflectance were not separated");
        const auto originalEnvironment = fixture.environment;
        const auto originalAlbedo = fixture.albedo;
        fixture.environment = fixture.Cube(2, 1.0f);
        const auto oldTintedFurnace = fixture.Draw(baseline.Get(), rough.Get(), 0, 1);
        const auto newTintedFurnace = fixture.Draw(updated.Get(), rough.Get(), 0, 1);
        Expect(Near(newTintedFurnace, {0.59736f, 0.12241f, 0.03060f, 1}, 0.001f),
            "Rough tinted metal did not match the bounded multiscattering response");
        const Color white{1,1,1,1};
        fixture.albedo = fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, &white, sizeof(white), 1);
        const auto oldFurnace = fixture.Draw(baseline.Get(), rough.Get(), 0, 1);
        const auto newFurnace = fixture.Draw(updated.Get(), rough.Get(), 0, 1);
        Expect(Near(oldFurnace, white) && Near(newFurnace, white), "Rough white metal lost energy in a uniform white environment");
        fixture.albedo = originalAlbedo;
        fixture.environment = fixture.Cube(256);
        fixture.SetVertexShader("VaryingReflection");
        const auto oldFootprint = fixture.Draw(baseline.Get(), smooth.Get(), 0, 1);
        const auto newFootprint = fixture.Draw(updated.Get(), smooth.Get(), 0, 1);
        Expect(newFootprint[0] > 0.15f && newFootprint[0] < 0.3f && Near(oldFootprint, newFootprint),
            "The previous minification result was not preserved");
        fixture.environment = fixture.Cube(16, 0.35f, 0.10f);
        fixture.SetVertexShader("GrazingView");
        const auto oldLobe = fixture.Draw(baseline.Get(), rough.Get(), 0, 1);
        const auto newLobe = fixture.Draw(updated.Get(), rough.Get(), 0, 1);
        Expect(newLobe[0] > 0.1f && newLobe[0] > oldLobe[0] * 3.0f,
            "The rough reflection did not move toward the surface normal");
        Expect(Near(fixture.Draw(baseline.Get(), smooth.Get(), 0, 1),
            fixture.Draw(updated.Get(), smooth.Get(), 0, 1)), "Polished metal shifted away from its mirror direction");
        fixture.SetVertexShader("Main");
        fixture.environment = originalEnvironment;
        Expect(Near(fixture.Draw(updated.Get(), occluded.Get(), 0, 1), {0,0,0,1}), "AO leaked indirect light");
        Expect(fixture.Draw(updated.Get(), partialAo.Get(), 0, 1)[0] > polished[0] * (128.0f / 255.0f),
            "Specular AO behaved like diffuse AO");
        const auto lit = fixture.Draw(updated.Get(), smooth.Get(), 1, 0);
        Expect(lit[0] > 0 && Near(lit, fixture.Draw(updated.Get(), occluded.Get(), 1, 0)),
            "AO attenuated direct light");
        Expect(Near(lit, fixture.Draw(updated.Get(), smooth.Get(), 1, 0, true)), "Zero-radius point light changed output");
        Expect(Near(lit, fixture.Draw(updated.Get(), smooth.Get(), 1, 0, false, false, -4)),
            "Out-of-range point lights changed output");
        const auto oldRoughDirect = fixture.Draw(baseline.Get(), rough.Get(), 1, 0);
        const auto newRoughDirect = fixture.Draw(updated.Get(), rough.Get(), 1, 0);
        Expect(oldRoughDirect[0] > 0.01f && std::abs(oldRoughDirect[0] * 3.141593f - newRoughDirect[0]) < 0.001f,
            "The terminator changed direct lighting on a flat normal");
        fixture.SetVertexShader("VaryingNormal");
        const auto oldVaryingRough = fixture.Draw(baseline.Get(), rough.Get(), 1, 0);
        const auto newVaryingRough = fixture.Draw(updated.Get(), rough.Get(), 1, 0);
        fixture.SetVertexShader("Main");
        std::printf("Rough metal with varying normals (red): %.5f -> %.5f.\n",
            oldVaryingRough[0], newVaryingRough[0]);
        Expect(newVaryingRough[0] > oldVaryingRough[0] && newVaryingRough[0] < 1.0f,
            "Projected-space filtering did not retain the rough metal highlight");
        Expect(std::abs(fixture.Draw(baseline.Get(), dielectric.Get(), 1, 0, false, false, 4)[0] *
            3.141593f - fixture.Draw(updated.Get(), dielectric.Get(), 1, 0, false, false, 4)[0]) < 0.004f,
            "Energy compensation changed the dielectric response too much");
        Expect(Near(fixture.Draw(alphaTest.Get(), smooth.Get(), 1, 1, false, true), clearColor), "Alpha test did not discard");
        Expect(fixture.Draw(alphaTest.Get(), smooth.Get(), 1, 1)[0] > 0, "Alpha test discarded an opaque sample");
        fixture.SetLightingClamps(0.05f, 1.0f);
        Expect(fixture.Draw(updated.Get(), smooth.Get(), 0, 1)[0] > 0.05f,
            "The diffuse clamp clipped the metallic reflection");
        fixture.SetLightingClamps(0.05f, 0.1f);
        Expect(std::abs(fixture.Draw(updated.Get(), smooth.Get(), 0, 1)[0] - 0.1f) < 0.0005f,
            "The final lighting clamp was not applied");
        fixture.SetLightingClamps(512, 512);
        std::printf("Material checks passed. Environment red: polished %.5f, rough %.5f, dielectric %.5f.\n",
            polished[0], matte[0], nonmetal[0]);
        std::printf("Below-mesh reflection red: %.5f -> %.5f.\n", oldHorizon[0], newHorizon[0]);
        std::printf("Rough white metal under uniform white illumination: %.5f -> %.5f.\n", oldFurnace[0], newFurnace[0]);
        std::printf("Rough tinted metal under uniform white illumination (red): %.5f -> %.5f.\n",
            oldTintedFurnace[0], newTintedFurnace[0]);
        std::printf("Rough metal under direct lighting (red): %.5f -> %.5f.\n", oldRoughDirect[0], newRoughDirect[0]);
        std::printf("Minified reflection red: %.5f -> %.5f.\n", oldFootprint[0], newFootprint[0]);
        std::printf("Back-lit mesh with a sun-facing normal map (red): %.5f -> %.5f.\n", oldLeak[0], newLeak[0]);
        std::printf("Grazing direct diffuse (red): %.5f -> %.5f.\n", oldGrazing[0], newGrazing[0]);
        std::printf("Grazing rough reflection with a directional cubemap (red): %.5f -> %.5f.\n", oldLobe[0], newLobe[0]);

        for (int lights : {0, 4, -4}) {
            for (auto* sample : {legacy.Get(), smooth.Get()}) {
                if (lights < 0 && sample == legacy.Get()) continue;
                fixture.Batch(baseline.Get(), sample, lights);
                fixture.Batch(updated.Get(), sample, lights);
                std::array<double, 5> oldTimes{}, newTimes{};
                for (size_t i = 0; i < oldTimes.size(); ++i) {
                    if (i % 2 == 0) {
                        oldTimes[i] = fixture.Batch(baseline.Get(), sample, lights);
                        newTimes[i] = fixture.Batch(updated.Get(), sample, lights);
                    } else {
                        newTimes[i] = fixture.Batch(updated.Get(), sample, lights);
                        oldTimes[i] = fixture.Batch(baseline.Get(), sample, lights);
                    }
                }
                std::sort(oldTimes.begin(), oldTimes.end());
                std::sort(newTimes.begin(), newTimes.end());
                std::printf("%s + %d %spoint lights, 200 draws (median ms): %.3f -> %.3f\n",
                    sample == legacy.Get() ? "legacy" : "PBR", std::abs(lights),
                    lights < 0 ? "out-of-range " : "", oldTimes[2], newTimes[2]);
            }
        }
        fixture.Batch(baseline.Get(), smooth.Get(), 0, false, 0);
        fixture.Batch(updated.Get(), smooth.Get(), 0, false, 0);
        std::array<double, 5> oldIndirectTimes{}, newIndirectTimes{};
        for (size_t i = 0; i < oldIndirectTimes.size(); ++i) {
            oldIndirectTimes[i] = fixture.Batch(baseline.Get(), smooth.Get(), 0, false, 0);
            newIndirectTimes[i] = fixture.Batch(updated.Get(), smooth.Get(), 0, false, 0);
        }
        std::sort(oldIndirectTimes.begin(), oldIndirectTimes.end());
        std::sort(newIndirectTimes.begin(), newIndirectTimes.end());
        std::printf("PBR indirect light only, 200 draws (median ms): %.3f -> %.3f\n",
            oldIndirectTimes[2], newIndirectTimes[2]);
        fixture.Batch(baselineAlphaTest.Get(), smooth.Get(), 4, true);
        fixture.Batch(alphaTest.Get(), smooth.Get(), 4, true);
        std::array<double, 5> oldCutoutTimes{}, newCutoutTimes{};
        for (size_t i = 0; i < oldCutoutTimes.size(); ++i) {
            oldCutoutTimes[i] = fixture.Batch(baselineAlphaTest.Get(), smooth.Get(), 4, true);
            newCutoutTimes[i] = fixture.Batch(alphaTest.Get(), smooth.Get(), 4, true);
        }
        std::sort(oldCutoutTimes.begin(), oldCutoutTimes.end());
        std::sort(newCutoutTimes.begin(), newCutoutTimes.end());
        std::printf("Alpha test, fully discarded + 4 point lights, 200 draws (median ms): %.3f -> %.3f\n",
            oldCutoutTimes[2], newCutoutTimes[2]);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
