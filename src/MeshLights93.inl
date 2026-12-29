// Exact 1.6.0 SE module and 25-light payload. The PS also checks the mirrored count.
static bool VerifiedMeshLights93()
{
    const auto module = GetModuleHandleW(L"NativeMeshLightFlickerFix.dll");
    wchar_t path[1024]{};
    const auto n = module ? GetModuleFileNameW(module,path,ARRAYSIZE(path)) : 0;
    if (!n || n>=ARRAYSIZE(path)) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD bytes = GetFileSize(file, nullptr);
    HANDLE mapping = bytes && bytes < (64u << 20) ? CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr) : nullptr;
    CloseHandle(file);
    if (!mapping) return false;
    auto data = static_cast<const BYTE*>(MapViewOfFile(mapping,FILE_MAP_READ,0,0,0));
    CloseHandle(mapping);
    if (!data) return false;
    constexpr BYTE expected[]={0x93,0xa1,0x2d,0x5f,0x27,0x20,0x6c,0xc2,0x91,0x2e,0xcb,0x1b,0xd2,0x6d,0xda,0x3d,0xa0,0x66,0xf2,0xef,0x4d,0x25,0x1f,0x0e,0x2a,0x0b,0xfb,0x76,0xdc,0x42,0x00,0xfb};
    BYTE hash[32]{};
    DWORD size = sizeof(hash);
    const bool ok = CryptHashCertificate2(L"SHA256",0,nullptr,data,bytes,hash,&size) &&
        size == sizeof(expected) && !memcmp(hash,expected,sizeof(hash));
    UnmapViewOfFile(data);
    return ok;
}
static bool MeshLightsReady93(ID3D11DeviceContext* context)
{
    static const bool supported = VerifiedMeshLights93();
    if (!supported) return false;
    ComPtr<ID3D11Buffer> geometry;
    context->PSGetConstantBuffers(2,1,&geometry);
    if (!geometry) return false;
    D3D11_BUFFER_DESC desc{};
    geometry->GetDesc(&desc);
    return desc.ByteWidth==106*16 && (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER);
}
