// Read-only bridge for one verified ENB build. Render-thread use only.
// Never request writes to ENB state or retain its views beyond the material binding.
static uintptr_t FindEnbCubeModule()
{
    wchar_t path[MAX_PATH]{};
    const auto length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return 0;
    auto* name = wcsrchr(path, 92);
    if (!name || wcscpy_s(name + 1, MAX_PATH - (name + 1 - path), L"d3d11.dll")) return 0;
    const auto module = GetModuleHandleW(path);
    auto base = reinterpret_cast<uintptr_t>(module);
    if (!module || reinterpret_cast<uintptr_t>(GetProcAddress(module, "ENBGetParameter")) - base != 0xf91d0) return 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    const DWORD bytes = GetFileSize(file, nullptr);
    HANDLE mapping = bytes && bytes < (64u << 20) ? CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr) : nullptr;
    CloseHandle(file);
    if (!mapping) return 0;
    auto data = static_cast<const BYTE*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0));
    CloseHandle(mapping);
    if (!data) return 0;
    constexpr BYTE expected[] = {0xbf,0xb7,0xff,0x22,0xa9,0x62,0xff,0xf9,0xa0,0xfa,0xa6,0xf0,0x7f,0x5a,0x43,0xb9,
        0x6e,0x43,0x05,0xcc,0x5c,0x9e,0xfb,0x0e,0xed,0xce,0xc8,0xd2,0x18,0x84,0x66,0x77};
    BYTE hash[32]{};
    DWORD size = sizeof(hash);
    const bool ok = CryptHashCertificate2(L"SHA256",0,nullptr,data,bytes,hash,&size) &&
        size == sizeof(expected) && !memcmp(hash,expected,sizeof(hash));
    UnmapViewOfFile(data);
    if (logMessage) logMessage(ok ? "ENB cube: verified 0.505 module.\n" : "ENB cube: unknown build, preserving fallback.\n");
    return ok ? base : 0;
}

static uintptr_t VerifiedEnbBase93()
{
    static const auto verified = FindEnbCubeModule();
    return verified;
}

// All offsets in this file belong to the exact hash checked above.
// The alternate t4 binding can be a 512px source cube. We want the
// processed HDR output after ENB has written its mip chain (+DE7D4).
static uintptr_t EnbModuleForContext(ID3D11DeviceContext* context)
{
    static const auto base = VerifiedEnbBase93();
    return base && reinterpret_cast<uintptr_t>((*reinterpret_cast<void***>(context))[8]) == base + 0x5c5d0 ? base : 0;
}

static ID3D11DeviceContext* EnbInnerContext(ID3D11DeviceContext* context)
{
    return *reinterpret_cast<ID3D11DeviceContext**>(reinterpret_cast<char*>(context) + 0x6c68);
}

static ID3D11ShaderResourceView* EnbCubeView(ID3D11DeviceContext* context, ID3D11Device* device,
    D3D11_SHADER_RESOURCE_VIEW_DESC& result)
{
    const auto base = EnbModuleForContext(context);
    if (!base) return nullptr;
    const auto enabled = [base](uintptr_t offset) { return *reinterpret_cast<const unsigned*>(base + offset) == 1; };
    if (!enabled(0x2319d0) || !enabled(0x63b5f0) || !enabled(0x63bea0)) return nullptr;
    auto* view = *reinterpret_cast<ID3D11ShaderResourceView* const*>(base + 0x442008);
    if (!view) return nullptr;

    // ENB can recreate views at the same address. Validate immutable descriptors per bind.
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        view->GetDesc(&sd);
        if (sd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURECUBE || sd.Format != DXGI_FORMAT_R11G11B10_FLOAT ||
            sd.TextureCube.MostDetailedMip || sd.TextureCube.MipLevels != 9) return nullptr;
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        view->GetResource(&resource);
        if (!resource || FAILED(resource.As(&texture))) return nullptr;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        if (desc.Width != 1024 || desc.Height != 1024 || desc.ArraySize != 6 || desc.MipLevels != 9 || desc.SampleDesc.Count != 1 ||
            !(desc.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE)) return nullptr;
        ComPtr<ID3D11Device> owner;
        view->GetDevice(&owner);
        if (owner.Get() != device) {
            auto* real = EnbInnerContext(context);
            if (!real) return nullptr;
            ComPtr<ID3D11Device> underlying;
            real->GetDevice(&underlying);
            if (owner.Get() != underlying.Get()) return nullptr;
        }
        result = sd;
    }

    return view;
}

// Adaptation is resolved after opaque geometry. Sampling the previous completed
// 1x1 texture here avoids a CPU sync and the current frame's output target.
static ID3D11ShaderResourceView* EnbHistoryView(ID3D11DeviceContext* context,
    ID3D11ShaderResourceView* cube)
{
    const auto base = EnbModuleForContext(context);
    if (!base || !cube || *reinterpret_cast<const unsigned*>(base + 0x63b548) != 1 ||
        *reinterpret_cast<const unsigned*>(base + 0x63b530) != 0) return nullptr;
    auto* history = *reinterpret_cast<ID3D11ShaderResourceView* const*>(base + 0x4423a0);
    if (!history) return nullptr;
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        history->GetDesc(&sd);
        if (sd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || sd.Format != DXGI_FORMAT_R32_FLOAT ||
            sd.Texture2D.MostDetailedMip != 0 || sd.Texture2D.MipLevels != 1) return nullptr;
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        history->GetResource(&resource);
        if (!resource || FAILED(resource.As(&texture))) return nullptr;
        D3D11_TEXTURE2D_DESC td{};
        texture->GetDesc(&td);
        if (td.Width != 1 || td.Height != 1 || td.ArraySize != 1 || td.MipLevels != 1 || td.SampleDesc.Count != 1) return nullptr;
        ComPtr<ID3D11Device> owner, expected;
        history->GetDevice(&owner);
        cube->GetDevice(&expected);
        if (!owner || owner.Get() != expected.Get()) return nullptr;

    }
    return history;
}

// Mirror the interior/exterior ILAmount selection at +D0FF2. This reports
// configured strength only, not pixel visibility or a measured irradiance.
static float EnbIndirectWeight(uintptr_t base)
{
    if (!base || *reinterpret_cast<const unsigned*>(base + 0x63b558) != 1 ||
        *reinterpret_cast<const unsigned*>(base + 0x231a88) != 1) return 0.f;
    const bool exterior = *reinterpret_cast<const unsigned*>(base + 0x63b45c) != 0;
    const float strength = *reinterpret_cast<const float*>(base + (exterior ? 0x231ac4 : 0x231ac8));
    return strength > 0.f ? std::min(1.f, strength) : 0.f;
}

// Numeric float packing in t122[27].w. Low six bits are feature flags,
// the next byte is the configured AOAmount, never a screen-space AO value.
static unsigned Features75(uintptr_t base,bool indirect,bool exposure,bool lamp,bool materials)
{
    if (!base) return 0;
    const auto on=[base](uintptr_t rva){return *reinterpret_cast<const unsigned*>(base+rva)==1;};
    unsigned features=(exposure?8u:0u)|(lamp?16u:0u)|(materials?32u:0u);
    if (!indirect) return features;
    if (on(0x63b58c) && on(0x63b394)) features|=1;
    if (on(0x63b590)) features|=2;
    if (on(0x63b578)) features|=4;
    if (on(0x63b558)) {
        float ao=*reinterpret_cast<const float*>(base+(on(0x63b45c)?0x231ab0:0x231ab4));
        if (ao>0.f && ao<16.f) features|=static_cast<unsigned>(255.f*std::min(ao,1.f)+0.5f)<<6;
    }
    return features;
}
