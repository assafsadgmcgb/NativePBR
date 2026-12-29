#include "TraceEnb68.inl"
// Only called by filtered, opt-in QA tracing. No staging or readback in ordinary play.
static void TraceCube67(ID3D11DeviceContext* context, UINT count, unsigned sample)
{
    const auto base = EnbModuleForContext(context);
    if (!base) return;
    auto* inner = EnbInnerContext(context);
    if (!inner) return;
    TraceEnb68(inner, base, sample);
    ComPtr<ID3D11ShaderResourceView> filtered;
    inner->PSGetShaderResources(textureSlots[ggxIndex],1,&filtered);
    char ggxLine[192];
    std::snprintf(ggxLine,sizeof(ggxLine),"Ggx75 sample=%u bound=%u updates=%u ambient=%u\n",
        sample, filtered && filtered.Get()==ggx75.view.Get() ? 1u : 0u, ggx75.updates,
        Features75(base,true,false,false,false));
    logMessage(ggxLine);
    ComPtr<ID3D11ShaderResourceView> view;
    inner->PSGetShaderResources(textureSlots[2], 1, &view);
    const auto word = [base](unsigned offset){ return *reinterpret_cast<const unsigned*>(base + offset); };
    D3D11_TEXTURE2D_DESC d{};
    unsigned checksum = 0;
    bool read = false;
    if (view) {
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (resource && SUCCEEDED(resource.As(&texture))) {
            texture->GetDesc(&d);
            if (d.Format == DXGI_FORMAT_R11G11B10_FLOAT && d.Width == 1024 && d.Height == 1024 &&
                d.MipLevels == 9 && d.ArraySize == 6 && sample % 10 == 1) {
                ComPtr<ID3D11Device> device;
                inner->GetDevice(&device);
                D3D11_TEXTURE2D_DESC stage{4,24,1,1,d.Format,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
                ComPtr<ID3D11Texture2D> readback;
                if (SUCCEEDED(device->CreateTexture2D(&stage, nullptr, &readback))) {
                    for (UINT face = 0; face < 6; ++face)
                        inner->CopySubresourceRegion(readback.Get(), 0, 0, face * 4, 0, texture.Get(),
                            D3D11CalcSubresource(8, face, 9), nullptr);
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    if (SUCCEEDED(inner->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                        for (UINT y = 0; y < 24; ++y) {
                            auto row = reinterpret_cast<const UINT*>(static_cast<const BYTE*>(mapped.pData) + y * mapped.RowPitch);
                            for (UINT x = 0; x < 4; ++x) checksum = checksum * 33u + row[x];
                        }
                        inner->Unmap(readback.Get(), 0);
                        read = true;
                    }
                }
            }
        }
    }
    char line[320];
    std::snprintf(line, sizeof(line), "Cube67 sample=%u indices=%u t125=%p width=%u faces=%u mip=%u fmt=%u read=%u checksum=%08x dc=%u ready=%u primary=%p effect=%u\n",
        sample, count, view.Get(), d.Width, d.ArraySize, d.MipLevels, d.Format, read, checksum,
        word(0x63b5f0), word(0x63bea0), *reinterpret_cast<void**>(base+0x442008), word(0x2319d0));
    logMessage(line);
}

