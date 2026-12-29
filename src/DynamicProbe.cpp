#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <wrl/client.h>

#include "DynamicProbe.h"
#include "DynamicProbeBytecode.h"
#include "LightingSettings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace NativePbr
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        using PresentCall = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
        constexpr UINT side = 64;
        constexpr UINT mipCount = 7;
        constexpr ULONGLONG maxPendingAge = 500;
        constexpr ULONGLONG maxPublishedAge = 1500;

        // Skyrim SE 1.5.97: Renderer renderTargets[kMAIN], depthStencils[kMAIN].
        constexpr std::size_t mainRtv = 0xa58 + 0x30 + 0x10;
        constexpr std::size_t mainSrv = mainRtv + 8;
        constexpr std::size_t mainDepthSrv = 0x1fb8 + 0x88;
        constexpr std::size_t firstSwapChain = 0x58 + 0x18;
        constexpr std::uintptr_t playerSingleton = 0x2f26ef8;
        constexpr std::size_t parentCellOffset = 0x60;
        constexpr std::size_t playerPositionOffset = 0x54; // TESObjectREFR::data.location
        constexpr float historyRadius = 512.f;
        constexpr std::uintptr_t calendarSingleton = 0x1ec0a80; // Address Library 514287
        // Skyrim SE 1.5.97: PlayerCamera::GetSingleton (Address Library 514642),
        // TESCamera::cameraRoot/currentState and NiAVObject::world (CommonLibSSE).
        constexpr std::uintptr_t cameraSingleton = 0x2ec59b8;
        constexpr std::size_t cameraRootOffset = 0x20;
        constexpr std::size_t cameraStateOffset = 0x28;
        constexpr std::size_t cameraWorldOffset = 0x7c;

        struct Cube
        {
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<ID3D11ShaderResourceView> base;
            ComPtr<ID3D11ShaderResourceView> filtered;
            ComPtr<ID3D11ShaderResourceView> distance, origin;
            ComPtr<ID3D11UnorderedAccessView> distanceOutput, originOutput;
            std::array<ComPtr<ID3D11UnorderedAccessView>, mipCount> mips;
        };

        struct CaptureInput
        {
            ComPtr<ID3D11ShaderResourceView> color, depth;
            ComPtr<ID3D11Buffer> frame;
            UINT firstConstant = 0, constantCount = 0;
        };

        struct SceneKey
        {
            const void* cell = nullptr;
            ID3D11ShaderResourceView* color = nullptr;
            ID3D11ShaderResourceView* depth = nullptr;
            bool operator==(const SceneKey&) const = default;
        };

        using Position = std::array<float, 3>;

        float MovementSquared(const Position& from, const Position& to)
        {
            const float x = to[0] - from[0], y = to[1] - from[1], z = to[2] - from[2];
            return x * x + y * y + z * z;
        }

        struct CameraPose
        {
            const void* state = nullptr;
            std::array<float, 9> basis{};
            Position position{};
        };

        bool IsCameraCut(const CameraPose& previous, const CameraPose& current)
        {
            if (!previous.state) return false;
            if (previous.state != current.state) return true;
            constexpr float cutDistance = 160.f;
            if (MovementSquared(previous.position, current.position) > cutDistance * cutDistance) return true;
            // trace(R_previous^T R_current) = 1 + 2 cos(relative rotation).
            // Reserve resets for unusually large single-frame rotations (over 105 degrees).
            constexpr float cutTrace = 0.4823619f;
            float trace = 0.f;
            for (std::size_t i = 0; i < previous.basis.size(); ++i)
                trace += previous.basis[i] * current.basis[i];
            return trace < cutTrace;
        }

        struct PendingUpdate
        {
            SceneKey scene;
            ULONGLONG started = 0;
            UINT nextMip = 0;
            bool reset = false;
        };

        struct GameTime
        {
            float hour = 0.f;
            float days = 0.f;
            bool valid = false;
        };

        struct Probe
        {
            IDXGISwapChain* swap = nullptr;
            const void* renderer = nullptr;
            ID3D11DeviceContext* immediate = nullptr;
            LogFunction log = nullptr;
            ComPtr<ID3D11DeviceContext1> work, immediate1;
            ComPtr<ID3D11ComputeShader> capture, summarize, prefilter;
            ComPtr<ID3D11ShaderResourceView> lighting;
            ComPtr<ID3D11UnorderedAccessView> lightingOutput;
            ComPtr<ID3D11SamplerState> sampler, pointSampler;
            ComPtr<ID3D11Texture2D> captureMips;
            ComPtr<ID3D11ShaderResourceView> captureMipView;
            ComPtr<ID3D11Buffer> cameraSnapshot;
            UINT cameraSnapshotSize = 0;
            std::array<ComPtr<ID3D11Buffer>, mipCount> constants;
            ComPtr<ID3D11Buffer> captureParameters;
            std::array<Cube, 2> cubes;
            CaptureInput input;
            SceneKey publishedScene;
            Position historyOrigin{}, previousCapturePosition{};
            ULONGLONG previousCaptureTime = 0;
            PendingUpdate pending;
            GameTime previousTime;
            CameraPose previousCamera;
            unsigned historyEpoch = 0;
            bool comparedCameraThisFrame = false;
            ULONGLONG lastPresent = 0, nextUpdate = 0, updated = 0, firstPublication = 0;
            ULONGLONG switchTime = 0;
            float switchAmount = 1.f;
            unsigned published = 0;
            bool reportedInput = false;
            bool reportedMismatch = false;

            ComPtr<ID3D11Texture2D> probeReadback;
            ComPtr<ID3D11Query> probeReadbackDone;
            char readbackPhase[24]{};
        };
        Probe probe;
        std::mutex probeMutex;
        std::unordered_map<void**, PresentCall> presentCallbacks;
        std::atomic_bool probeAvailable{};
        std::atomic<unsigned> requestedHistoryEpoch{0};
        LogFunction probeLog = nullptr;
        PatchFunction patchPresent = nullptr;
        IDXGISwapChain* attemptedChain = nullptr;
        ID3D11DeviceContext* attemptedContext = nullptr;
        ULONGLONG nextAttachAttempt = 0;

        PresentCall KnownPresent(void** table)
        {
            const auto found = presentCallbacks.find(table);
            if (found != presentCallbacks.end()) return found->second;
            // An interop component may copy an already-patched table.
            if (presentCallbacks.empty()) return nullptr;
            const auto known = presentCallbacks.begin()->second;
            return std::all_of(presentCallbacks.begin(), presentCallbacks.end(),
                [known](const auto& entry) { return entry.second == known; }) ? known : nullptr;
        }

        template<class T>
        T Field(const void* base, std::size_t offset)
        {
            return *reinterpret_cast<const T*>(static_cast<const unsigned char*>(base) + offset);
        }

        CameraPose ReadCameraPose()
        {
            const auto* game = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
            const auto* camera = Field<const void*>(game, cameraSingleton);
            if (!camera) return {};
            const auto* root = Field<const void*>(camera, cameraRootOffset);
            const auto* state = Field<const void*>(camera, cameraStateOffset);
            if (!root || !state) return {};
            const auto basis = Field<std::array<float, 9>>(root, cameraWorldOffset);
            const auto position = Field<Position>(root, cameraWorldOffset + sizeof(basis));
            const auto finite = [](float x) { return std::isfinite(x); };
            if (!std::all_of(basis.begin(), basis.end(), finite) ||
                !std::all_of(position.begin(), position.end(), finite)) return {};
            return {state, basis, position};
        }

        void InvalidateProbeHistory()
        {
            // Render thread only. Cancel unpublished GGX work and captured input, and
            // hide published SRVs; keep GPU allocations for the next cold capture.
            probe.input = {};
            probe.pending = {};
            probe.publishedScene = {};
            probe.updated = 0;
            probe.firstPublication = 0;
            probe.nextUpdate = 0;
            probe.historyOrigin = {};
            probe.previousCapturePosition = {};
            probe.previousCaptureTime = 0;
            probe.previousTime = {};
            probe.probeReadbackDone.Reset();
        }

        void ConsumeRequestedHistoryReset()
        {
            const auto requested = requestedHistoryEpoch.load(std::memory_order_acquire);
            if (requested != probe.historyEpoch) {
                probe.historyEpoch = requested;
                InvalidateProbeHistory();
                probe.previousCamera = {};
                probe.comparedCameraThisFrame = false;
            }
        }

        void CheckProbeHistory()
        {
            ConsumeRequestedHistoryReset();
            if (probe.comparedCameraThisFrame) return;
            probe.comparedCameraThisFrame = true;
            const auto current = ReadCameraPose();
            if (IsCameraCut(probe.previousCamera, current)) InvalidateProbeHistory();
            probe.previousCamera = current;
        }

        void CheckProbeReadback()
        {
            if (!probe.probeReadbackDone || probe.immediate->GetData(probe.probeReadbackDone.Get(), nullptr, 0,
                    D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK) return;
            unsigned coverage = 0;
            unsigned long long fingerprint = 14695981039346656037ull;
            for (UINT face = 0; face < 6; ++face) {
                D3D11_MAPPED_SUBRESOURCE data{};
                if (FAILED(probe.immediate->Map(probe.probeReadback.Get(), face, D3D11_MAP_READ, 0, &data))) continue;
                const auto* sample = static_cast<const std::uint16_t*>(data.pData);
                coverage += sample[3] > 0x2400 ? 1 : 0;
                for (UINT component = 0; component < 4; ++component)
                    fingerprint = (fingerprint ^ sample[component]) * 1099511628211ull;
                probe.immediate->Unmap(probe.probeReadback.Get(), face);
            }
            if (MaterialTraceEnabled()) {
                char line[160]{};
                std::snprintf(line, sizeof(line), "NativePBR dynamic probe: phase=%s coveredFaces=%u/6 mip5Hash=%016llx.\n",
                    probe.readbackPhase, coverage, fingerprint);
                probe.log(line);
            }
            probe.probeReadbackDone.Reset();
        }

        void QueueProbeReadback(const Cube& cube, ID3D11DeviceContext* work)
        {
            ComPtr<ID3D11Device> device;
            work->GetDevice(&device);
            if (!probe.probeReadback) {
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = desc.Height = desc.MipLevels = desc.SampleDesc.Count = 1;
                desc.ArraySize = 6;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.Usage = D3D11_USAGE_STAGING;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &probe.probeReadback))) return;
            }
            const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
            if (FAILED(device->CreateQuery(&query, &probe.probeReadbackDone))) return;
            for (UINT face = 0; face < 6; ++face) {
                work->CopySubresourceRegion(probe.probeReadback.Get(), face, 0, 0, 0, cube.texture.Get(),
                    D3D11CalcSubresource(mipCount - 1, face, mipCount), nullptr);
            }
            work->End(probe.probeReadbackDone.Get());
        }

        bool CreateReprojectionViews(ID3D11Device* device, Cube& cube)
        {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = side;
            desc.MipLevels = 1;
            desc.ArraySize = 6;
            desc.Format = DXGI_FORMAT_R32_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
            ComPtr<ID3D11Texture2D> distances;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &distances))) return false;

            D3D11_SHADER_RESOURCE_VIEW_DESC input{};
            input.Format = desc.Format;
            input.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            input.TextureCube.MipLevels = 1;
            D3D11_UNORDERED_ACCESS_VIEW_DESC output{};
            output.Format = desc.Format;
            output.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
            output.Texture2DArray.ArraySize = desc.ArraySize;
            if (FAILED(device->CreateShaderResourceView(distances.Get(), &input, &cube.distance)) ||
                FAILED(device->CreateUnorderedAccessView(distances.Get(), &output, &cube.distanceOutput))) return false;

            const D3D11_BUFFER_DESC originDesc{16, D3D11_USAGE_DEFAULT,
                D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS};
            ComPtr<ID3D11Buffer> origin;
            if (FAILED(device->CreateBuffer(&originDesc, nullptr, &origin))) return false;
            input = {};
            input.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            input.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            input.Buffer.NumElements = 1;
            output = {};
            output.Format = input.Format;
            output.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            output.Buffer.NumElements = 1;
            return SUCCEEDED(device->CreateShaderResourceView(origin.Get(), &input, &cube.origin)) &&
                SUCCEEDED(device->CreateUnorderedAccessView(origin.Get(), &output, &cube.originOutput));
        }

        bool CreateCube(ID3D11Device* device, Cube& cube)
        {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = side;
            desc.ArraySize = 6;
            desc.MipLevels = mipCount;
            desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
            desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &cube.texture))) return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = desc.Format;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            view.TextureCube.MipLevels = 1;
            if (FAILED(device->CreateShaderResourceView(cube.texture.Get(), &view, &cube.base))) return false;
            view.TextureCube.MipLevels = mipCount;
            if (FAILED(device->CreateShaderResourceView(cube.texture.Get(), &view, &cube.filtered))) return false;
            for (UINT mip = 0; mip < mipCount; ++mip) {
                D3D11_UNORDERED_ACCESS_VIEW_DESC output{};
                output.Format = desc.Format;
                output.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
                output.Texture2DArray.MipSlice = mip;
                output.Texture2DArray.ArraySize = 6;
                if (FAILED(device->CreateUnorderedAccessView(cube.texture.Get(), &output, &cube.mips[mip]))) return false;
            }
            return true;
        }

        void CreateCaptureMips(ID3D11Device* device)
        {
            constexpr auto format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            UINT support = 0;
            if (FAILED(device->CheckFormatSupport(format, &support)) || !(support & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
                return;

            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = side;
            desc.MipLevels = mipCount;
            desc.ArraySize = 6;
            desc.Format = format;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
            ComPtr<ID3D11Texture2D> texture;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) return;

            D3D11_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = format;
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
            view.TextureCube.MipLevels = mipCount;
            if (SUCCEEDED(device->CreateShaderResourceView(texture.Get(), &view, &probe.captureMipView)))
                probe.captureMips = std::move(texture);
        }

        struct ProbeParameters
        {
            UINT resetHistory;
            float roughness;
            float historyRetention;
            float disableReprojection;
        };
        static_assert(sizeof(ProbeParameters) == 16);

        bool InitializeGpu(ID3D11Device* device)
        {
            ComPtr<ID3D11DeviceContext> work;
            if (FAILED(device->CreateDeferredContext(0, &work)) || FAILED(work.As(&probe.work)) ||
                FAILED(device->CreateComputeShader(dynamicProbeCapture, sizeof(dynamicProbeCapture), nullptr, &probe.capture)) ||
                FAILED(device->CreateComputeShader(dynamicProbeSummarize, sizeof(dynamicProbeSummarize), nullptr, &probe.summarize)) ||
                FAILED(device->CreateComputeShader(dynamicProbePrefilter, sizeof(dynamicProbePrefilter), nullptr, &probe.prefilter))) return false;

            const D3D11_BUFFER_DESC lightingDesc{16, D3D11_USAGE_DEFAULT,
                D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS};
            ComPtr<ID3D11Buffer> lighting;
            D3D11_SHADER_RESOURCE_VIEW_DESC lightingView{};
            lightingView.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            lightingView.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            lightingView.Buffer.NumElements = 1;
            D3D11_UNORDERED_ACCESS_VIEW_DESC lightingUav{};
            lightingUav.Format = lightingView.Format;
            lightingUav.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            lightingUav.Buffer.NumElements = 1;
            if (FAILED(device->CreateBuffer(&lightingDesc, nullptr, &lighting)) ||
                FAILED(device->CreateShaderResourceView(lighting.Get(), &lightingView, &probe.lighting)) ||
                FAILED(device->CreateUnorderedAccessView(lighting.Get(), &lightingUav, &probe.lightingOutput))) return false;

            D3D11_SAMPLER_DESC sampler{};
            sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sampler.MaxAnisotropy = 1;
            sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
            sampler.MaxLOD = D3D11_FLOAT32_MAX;
            if (FAILED(device->CreateSamplerState(&sampler, &probe.sampler))) return false;
            sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            if (FAILED(device->CreateSamplerState(&sampler, &probe.pointSampler))) return false;
            D3D11_BUFFER_DESC parametersDesc{};
            parametersDesc.ByteWidth = sizeof(ProbeParameters);
            parametersDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            parametersDesc.Usage = D3D11_USAGE_DEFAULT;
            if (FAILED(device->CreateBuffer(&parametersDesc, nullptr, &probe.captureParameters))) return false;
            parametersDesc.Usage = D3D11_USAGE_IMMUTABLE;
            for (UINT mip = 1; mip < mipCount; ++mip) {
                const ProbeParameters parameters{0, float(mip) / (mipCount - 1), 0.f, 0.f};
                const D3D11_SUBRESOURCE_DATA data{&parameters, 0, 0};
                if (FAILED(device->CreateBuffer(&parametersDesc, &data, &probe.constants[mip]))) return false;
            }
            for (auto& cube : probe.cubes) {
                if (!CreateCube(device, cube) || !CreateReprojectionViews(device, cube)) return false;
            }
            CreateCaptureMips(device);
            return true;
        }

        bool Submit()
        {
            ComPtr<ID3D11CommandList> commands;
            if (FAILED(probe.work->FinishCommandList(FALSE, &commands))) return false;
            probe.immediate->ExecuteCommandList(commands.Get(), TRUE);
            return true;
        }

        bool Capture(const CaptureInput& input, bool reset, float retention)
        {
            auto& output = probe.cubes[1 - probe.published];
            auto* work = probe.work.Get();
            work->CSSetShader(probe.capture.Get(), nullptr, 0);
            work->CSSetSamplers(1, 1, probe.pointSampler.GetAddressOf());
            work->CSSetSamplers(0, 1, probe.sampler.GetAddressOf());
            const ProbeParameters parameters{reset ? 1u : 0u, 0.f, retention, ProbeReprojectionEnabled() ? 0.f : 1.f};
            work->UpdateSubresource(probe.captureParameters.Get(), 0, nullptr, &parameters, 0, 0);
            work->CSSetConstantBuffers(0, 1, probe.captureParameters.GetAddressOf());
            work->CSSetConstantBuffers1(1, 1, input.frame.GetAddressOf(), &input.firstConstant, &input.constantCount);
            const auto& previous = probe.cubes[probe.published];
            ID3D11ShaderResourceView* resources[]{input.color.Get(), input.depth.Get(),
                reset ? nullptr : previous.base.Get(), nullptr,
                reset ? nullptr : previous.origin.Get(), reset ? nullptr : previous.distance.Get()};
            work->CSSetShaderResources(0, ARRAYSIZE(resources), resources);
            ID3D11UnorderedAccessView* outputs[]{output.mips[0].Get(), nullptr,
                output.distanceOutput.Get(), output.originOutput.Get()};
            work->CSSetUnorderedAccessViews(0, ARRAYSIZE(outputs), outputs, nullptr);
            work->Dispatch(side / 8, side / 8, 6);

            ID3D11UnorderedAccessView* cleared[ARRAYSIZE(outputs)]{};
            work->CSSetUnorderedAccessViews(0, ARRAYSIZE(cleared), cleared, nullptr);
            if (probe.captureMipView) {
                for (UINT face = 0; face < 6; ++face) {
                    const UINT subresource = D3D11CalcSubresource(0, face, mipCount);
                    work->CopySubresourceRegion(probe.captureMips.Get(), subresource, 0, 0, 0,
                        output.texture.Get(), subresource, nullptr);
                }
                work->GenerateMips(probe.captureMipView.Get());
            }
            work->CSSetShader(probe.summarize.Get(), nullptr, 0);
            work->CSSetShaderResources(2, 1, output.base.GetAddressOf());
            work->CSSetUnorderedAccessViews(1, 1, probe.lightingOutput.GetAddressOf(), nullptr);
            work->Dispatch(1, 1, 1);
            return Submit();
        }

        void FilterPending(ULONGLONG now)
        {
            auto& pending = probe.pending;
            const UINT endMip = pending.nextMip == 1 ? 2 : mipCount;
            auto& output = probe.cubes[1 - probe.published];
            auto* work = probe.work.Get();
            work->CSSetShader(probe.prefilter.Get(), nullptr, 0);
            work->CSSetSamplers(0, 1, probe.sampler.GetAddressOf());
            auto* filterSource = probe.captureMipView ? probe.captureMipView.Get() : output.base.Get();
            ID3D11ShaderResourceView* resources[]{filterSource, probe.lighting.Get()};
            work->CSSetShaderResources(2, 2, resources);
            for (UINT mip = pending.nextMip; mip < endMip; ++mip) {
                work->CSSetConstantBuffers(0, 1, probe.constants[mip].GetAddressOf());
                work->CSSetUnorderedAccessViews(0, 1, output.mips[mip].GetAddressOf(), nullptr);
                const UINT groups = ((side >> mip) + 7) / 8;
                work->Dispatch(groups, groups, 6);
            }

            bool queued = false;
            if (endMip == mipCount && MaterialTraceEnabled() && !probe.probeReadbackDone) {
                char phase[sizeof(probe.readbackPhase)]{};
                GetEnvironmentVariableA("ARENA_QA_LIGHT_PHASE", phase, sizeof(phase));
                if (pending.reset || std::strcmp(phase, probe.readbackPhase) != 0) {
                    ID3D11UnorderedAccessView* none = nullptr;
                    work->CSSetUnorderedAccessViews(0, 1, &none, nullptr);
                    QueueProbeReadback(output, work);
                    queued = bool(probe.probeReadbackDone);
                    if (queued) std::memcpy(probe.readbackPhase, phase, sizeof(phase));
                }
            }
            if (!Submit()) {
                if (queued) probe.probeReadbackDone.Reset();
                pending = {};
                return;
            }
            if (endMip < mipCount) {
                pending.nextMip = endMip;
                return;
            }

            probe.published = 1 - probe.published;
            probe.publishedScene = pending.scene;
            probe.updated = now;
            if (pending.reset) probe.firstPublication = now;
            if (pending.reset) probe.log("NativePBR dynamic probe: published capture, inferred lighting and GGX across three frames.\n");
            pending = {};
        }

        const void* CurrentPlayer()
        {
            const auto* game = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
            return Field<const void*>(game, playerSingleton);
        }

        GameTime ReadGameTime()
        {
            const auto* game = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
            const auto* calendar = Field<const void*>(game, calendarSingleton);
            if (!calendar) return {};
            const auto* hour = Field<const void*>(calendar, 0x20);
            const auto* days = Field<const void*>(calendar, 0x28);
            if (!hour || !days) return {};
            const float currentHour = Field<float>(hour, 0x34);
            const float currentDays = Field<float>(days, 0x34);
            return {currentHour, currentDays, std::isfinite(currentHour) && std::isfinite(currentDays)};
        }

        void UpdateProbeOnPresent()
        {
            CheckProbeHistory();
            probe.comparedCameraThisFrame = false;
            const auto now = GetTickCount64();
            const auto duration = ProbeTransitionMilliseconds();
            const bool requested = DynamicProbeRequested();
            if (duration > 0 && probe.switchTime) {
                const float delta = float(now - probe.switchTime) / float(duration);
                probe.switchAmount = std::clamp(probe.switchAmount + (requested ? delta : -delta), 0.f, 1.f);
            } else {
                probe.switchAmount = requested ? 1.f : 0.f;
            }
            probe.switchTime = now;
            if (!requested) {
                probe.input = {};
                probe.pending = {};
                probe.nextUpdate = 0;
                probe.previousTime = {};
                if (probe.switchAmount == 0.f || (probe.updated && MaterialPreviewBypassed())) {
                    probe.updated = 0;
                    probe.probeReadbackDone.Reset();
                }
                return;
            }
            CheckProbeReadback();
            auto input = std::move(probe.input);
            const auto* player = CurrentPlayer();
            const auto* cell = player ? Field<const void*>(player, parentCellOffset) : nullptr;
            const auto position = player ? Field<Position>(player, playerPositionOffset) : Position{};
            const bool moved = player && MovementSquared(probe.historyOrigin, position) > historyRadius * historyRadius;
            const SceneKey current{cell, Field<ID3D11ShaderResourceView*>(probe.renderer, mainSrv),
                Field<ID3D11ShaderResourceView*>(probe.renderer, mainDepthSrv)};
            const auto gameTime = ReadGameTime();
            const float tolerance = 0.04f + 0.0001f * float(now - probe.lastPresent);
            const bool timeJump = probe.previousTime.valid && gameTime.valid &&
                (std::abs(std::remainder(gameTime.hour - probe.previousTime.hour, 24.f)) > tolerance ||
                    std::abs(gameTime.days - probe.previousTime.days) * 24.f > tolerance);
            probe.previousTime = gameTime;
            probe.lastPresent = now;
            if (timeJump || (probe.updated && (moved || probe.publishedScene != current ||
                now - probe.updated > maxPublishedAge))) {
                probe.updated = 0;
                probe.nextUpdate = 0;
            }
            if (probe.pending.nextMip && (timeJump || moved || (!probe.pending.reset && !probe.updated) ||
                probe.pending.scene != current ||
                now - probe.pending.started > maxPendingAge)) {
                probe.pending = {};
                probe.nextUpdate = 0;
            }
            if (probe.pending.nextMip) {
                FilterPending(now);
            } else if (current.cell && input.frame && input.color.Get() == current.color &&
                input.depth.Get() == current.depth && now >= probe.nextUpdate) {
                const bool reset = !probe.updated;
                probe.nextUpdate = now + ProbeCaptureMilliseconds();
                // Decay in real time so a different capture interval does not change persistence.
                // Translation invalidates screen-derived directions faster than standing still.
                const float seconds = reset ? 0.f : float(now - probe.previousCaptureTime) * 0.001f;
                const float travel = reset ? 0.f : std::sqrt(MovementSquared(probe.previousCapturePosition, position));
                const float retention = reset ? 0.f : std::exp(-0.204f * seconds - travel / 128.f);
                if (Capture(input, reset, retention)) {
                    probe.previousCaptureTime = now;
                    probe.previousCapturePosition = position;
                    if (reset) probe.historyOrigin = position;
                    probe.pending = {current, now, 1, reset};
                }
            }
        }

        HRESULT STDMETHODCALLTYPE OnPresent(IDXGISwapChain* chain, UINT interval, UINT flags)
        {
            PresentCall downstream{};
            {
                const std::lock_guard lock(probeMutex);
                auto** table = *reinterpret_cast<void***>(chain);
                downstream = KnownPresent(table);
                if (!downstream) return E_UNEXPECTED;
                if (chain == probe.swap && !(flags & DXGI_PRESENT_TEST)) UpdateProbeOnPresent();
            }
            return downstream(chain, interval, flags);
        }

        bool TextureDescription(ID3D11ShaderResourceView* view, D3D11_TEXTURE2D_DESC& desc, DXGI_FORMAT& format)
        {
            if (!view) return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            view->GetDesc(&srv);
            if (srv.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || srv.Texture2D.MostDetailedMip != 0) return false;
            ComPtr<ID3D11Resource> resource;
            ComPtr<ID3D11Texture2D> texture;
            view->GetResource(&resource);
            if (FAILED(resource.As(&texture))) return false;
            texture->GetDesc(&desc);
            format = srv.Format;
            return desc.ArraySize == 1 && desc.SampleDesc.Count == 1;
        }
    }

    unsigned RenderGeneration99(unsigned frame) noexcept
    {
        static thread_local unsigned previousFrame{}, generation{}, epoch{};
        static thread_local CameraPose previous{};
        static thread_local const void* cell{};
        if(generation && frame==previousFrame)return generation;
        auto pose=ReadCameraPose();
        const auto* player=CurrentPlayer();
        const auto* parent=player ? Field<const void*>(player,parentCellOffset) : nullptr;
        const auto current=requestedHistoryEpoch.load(std::memory_order_acquire);
        if(!generation || current!=epoch || parent!=cell || frame-previousFrame>1 ||
           (!previous.state && pose.state) || IsCameraCut(previous,pose))++generation;
        previous=pose; previousFrame=frame; epoch=current; cell=parent;
        return generation;
    }

    void ConfigureDynamicProbe(LogFunction log, PatchFunction patch)
    {
        probeLog = log;
        patchPresent = patch;
    }

    void RequestDynamicProbeHistoryReset() noexcept
    {
        // SKSE lifecycle callback may run off the render thread; publish intent only.
        requestedHistoryEpoch.fetch_add(1, std::memory_order_release);
    }

    static void InstallDynamicProbe(IDXGISwapChain* chain, ID3D11DeviceContext* context, const void* renderer)
    {
        if (!chain) return;
        const auto now = GetTickCount64();
        if (chain == attemptedChain && context == attemptedContext && now < nextAttachAttempt) return;
        attemptedChain = chain;
        attemptedContext = context;
        nextAttachAttempt = now + 2000;
        probeAvailable.store(false, std::memory_order_relaxed);
        const bool reuseResources = probe.immediate == context && probe.work;
        if (reuseResources) {
            probe.swap = nullptr;
            InvalidateProbeHistory();
        } else {
            probe = {};
        }
        auto** table = *reinterpret_cast<void***>(chain);
        if (!presentCallbacks.contains(table)) {
            auto* previous = table[8];
            const bool copied = previous == reinterpret_cast<void*>(&OnPresent);
            const auto downstream = copied ? KnownPresent(table) : reinterpret_cast<PresentCall>(previous);
            if (!downstream) return;
            presentCallbacks.emplace(table, downstream);
            if (!copied && !patchPresent(&table[8], previous, reinterpret_cast<void*>(&OnPresent))) {
                presentCallbacks.erase(table);
                probeLog("NativePBR dynamic probe: could not chain Present; using static reflection.\n");
                return;
            }
        }
        if (!reuseResources) {
            ComPtr<ID3D11Device> device;
            context->GetDevice(&device);
            if (FAILED(context->QueryInterface(IID_PPV_ARGS(&probe.immediate1))) || !InitializeGpu(device.Get())) {
                probe = {};
                probeLog("NativePBR dynamic probe: GPU initialization failed; using static reflection.\n");
                return;
            }
        }
        probe.swap = chain;
        probe.renderer = renderer;
        probe.immediate = context;
        probe.log = probeLog;
        nextAttachAttempt = 0;
        probeAvailable.store(true, std::memory_order_relaxed);
        probeLog("NativePBR dynamic probe: experimental capture enabled.\n");
    }

    void ObserveDynamicProbeDraw(ID3D11DeviceContext* context, const void* renderer)
    {
        if (!patchPresent) return;
        const std::lock_guard lock(probeMutex);
        auto* chain = Field<IDXGISwapChain*>(renderer, firstSwapChain);
        if (!chain) {
            if (probe.immediate) {
                probeAvailable.store(false, std::memory_order_relaxed);
                probe = {};
                attemptedChain = nullptr;
            }
            return;
        }
        if (chain != probe.swap || context != probe.immediate || renderer != probe.renderer) {
            InstallDynamicProbe(chain, context, renderer);
        }
        if (context != probe.immediate) return;
        CheckProbeHistory();
        if (probe.input.frame || probe.pending.nextMip ||
            GetTickCount64() < probe.nextUpdate) return;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11DepthStencilView> depthTarget;
        context->OMGetRenderTargets(1, &target, &depthTarget);
        const bool mainTarget = target.Get() == Field<ID3D11RenderTargetView*>(renderer, mainRtv);
        const bool diagnostic = MaterialTraceEnabled() && !probe.reportedMismatch;
        if ((!target || !mainTarget || !depthTarget) && !diagnostic) return;
        auto* color = Field<ID3D11ShaderResourceView*>(renderer, mainSrv);
        auto* depth = Field<ID3D11ShaderResourceView*>(renderer, mainDepthSrv);
        D3D11_TEXTURE2D_DESC colorDesc{}, depthDesc{};
        DXGI_FORMAT colorFormat{}, depthFormat{};
        const bool mainColor = TextureDescription(color, colorDesc, colorFormat);
        const bool mainDepth = TextureDescription(depth, depthDesc, depthFormat);
        if (diagnostic) {
            probe.reportedMismatch = true;
            char line[160]{};
            std::snprintf(line, sizeof(line), "NativePBR dynamic probe: observed mainRT=%d depthBound=%d mainColor=%u %ux%u mainDepth=%u %ux%u.\n",
                mainTarget, bool(depthTarget),
                colorFormat, colorDesc.Width, colorDesc.Height, depthFormat, depthDesc.Width, depthDesc.Height);
            probe.log(line);
        }
        if (!target || !mainTarget || !depthTarget ||
            !mainColor || !mainDepth ||
            (colorFormat != DXGI_FORMAT_R16G16B16A16_FLOAT && colorFormat != DXGI_FORMAT_R11G11B10_FLOAT) ||
            (depthFormat != DXGI_FORMAT_R32_FLOAT && depthFormat != DXGI_FORMAT_R24_UNORM_X8_TYPELESS &&
                depthFormat != DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS && depthFormat != DXGI_FORMAT_R16_UNORM) ||
            colorDesc.Width != depthDesc.Width || colorDesc.Height != depthDesc.Height) return;
        ComPtr<ID3D11Resource> boundDepth, sourceDepth;
        depthTarget->GetResource(&boundDepth);
        depth->GetResource(&sourceDepth);
        if (boundDepth.Get() != sourceDepth.Get()) return;
        CaptureInput input;
        probe.immediate1->PSGetConstantBuffers1(12, 1, &input.frame, &input.firstConstant, &input.constantCount);
        if (!input.frame || input.constantCount < 48) return;
        D3D11_BUFFER_DESC frameDesc{};
        input.frame->GetDesc(&frameDesc);
        // The shader reads c0..c43. D3D11.1 binds ranges in 16-constant units,
        // so the declared range rounds up to 48 even on a 44-constant buffer.
        constexpr UINT requiredConstants = 44;
        constexpr UINT alignedConstants = 48;
        const UINT bufferConstants = frameDesc.ByteWidth / 16;
        if (input.firstConstant > bufferConstants || bufferConstants - input.firstConstant < requiredConstants) return;
        if (!probe.cameraSnapshot || probe.cameraSnapshotSize != frameDesc.ByteWidth) {
            ComPtr<ID3D11Device> device;
            context->GetDevice(&device);
            D3D11_BUFFER_DESC snapshot{};
            snapshot.ByteWidth = frameDesc.ByteWidth;
            snapshot.Usage = D3D11_USAGE_DEFAULT;
            snapshot.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            ComPtr<ID3D11Buffer> copy;
            if (FAILED(device->CreateBuffer(&snapshot, nullptr, &copy))) return;
            probe.cameraSnapshot = std::move(copy);
            probe.cameraSnapshotSize = frameDesc.ByteWidth;
        }
        context->CopyResource(probe.cameraSnapshot.Get(), input.frame.Get());
        input.frame = probe.cameraSnapshot;
        input.constantCount = alignedConstants;
        input.color = color;
        input.depth = depth;
        probe.input = std::move(input);
        if (!probe.reportedInput) {
            probe.reportedInput = true;
            char line[160]{};
            std::snprintf(line, sizeof(line), "NativePBR dynamic probe: matched main color=%u depth=%u %ux%u, PerFrame=%u:%u of %u.\n",
                colorFormat, depthFormat, colorDesc.Width, colorDesc.Height, probe.input.firstConstant, probe.input.constantCount, bufferConstants);
            probe.log(line);
        }
    }

    ID3D11ShaderResourceView* DynamicProbeView(ID3D11DeviceContext* context, float& opacity, ID3D11ShaderResourceView** hitDistance)
    {
        opacity = 0.f;
        if (hitDistance) *hitDistance = nullptr;
        if (!probeAvailable.load(std::memory_order_relaxed)) return nullptr;
        const std::lock_guard lock(probeMutex);
        if (!context || context != probe.immediate) return nullptr;
        CheckProbeHistory();
        if (!probe.updated ||
            (!DynamicProbeRequested() && MaterialPreviewBypassed())) return nullptr;
        const auto now = GetTickCount64();
        const auto age = now - probe.updated;
        const auto* player = CurrentPlayer();
        if (!player || age >= maxPublishedAge ||
            Field<const void*>(player, parentCellOffset) != probe.publishedScene.cell ||
            Field<ID3D11ShaderResourceView*>(probe.renderer, mainSrv) != probe.publishedScene.color ||
            Field<ID3D11ShaderResourceView*>(probe.renderer, mainDepthSrv) != probe.publishedScene.depth) return nullptr;
        const float distanceSquared = MovementSquared(probe.historyOrigin, Field<Position>(player, playerPositionOffset));
        constexpr float maximumDistanceSquared = historyRadius * historyRadius;
        if (distanceSquared >= maximumDistanceSquared) return nullptr;

        const auto duration = ProbeTransitionMilliseconds();
        opacity = 1.f;
        if (duration > 0) {
            constexpr float startDistanceSquared = 0.5625f * maximumDistanceSquared;
            const auto smooth = [](float value) {
                value = std::clamp(value, 0.f, 1.f);
                return value * value * (3.f - 2.f * value);
            };
            const float entering = smooth(float(now - probe.firstPublication) / float(duration));
            const float expiration = smooth(float(maxPublishedAge - age) / float(duration));
            const float travel = smooth((maximumDistanceSquared - distanceSquared) /
                (maximumDistanceSquared - startDistanceSquared));
            // Quantize the material constants, retaining reusable immutable state buffers.
            opacity = std::round(16.f * std::min({entering, expiration, travel, smooth(probe.switchAmount)})) / 16.f;
        }
        if (!duration && !DynamicProbeRequested()) opacity = 0.f;
        if (opacity <= 0.f) return nullptr;
        const auto& published = probe.cubes[probe.published];
        if (hitDistance) *hitDistance = published.distance.Get();
        return published.filtered.Get();
    }
}
