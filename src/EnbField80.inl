// Requires a verified module and an immediate context from the rendering device.
// The renderer owns all inputs. The binding holds references for one draw only.
static ID3D11ShaderResourceView* FieldView80(uintptr_t base, uintptr_t slot,
    ID3D11Device* owner, DXGI_FORMAT format, UINT width, UINT height)
{
    auto* view=*reinterpret_cast<ID3D11ShaderResourceView* const*>(base+slot);
    if (!view || !owner || !width || !height) return nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    view->GetDesc(&sd);
    if (sd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || sd.Format!=format ||
        sd.Texture2D.MostDetailedMip || sd.Texture2D.MipLevels!=1) return nullptr;
    ComPtr<ID3D11Device> actual;
    view->GetDevice(&actual);
    if (actual.Get()!=owner) return nullptr;
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    view->GetResource(&resource);
    if (!resource || FAILED(resource.As(&texture))) return nullptr;
    D3D11_TEXTURE2D_DESC d{};
    texture->GetDesc(&d);
    if (d.Width!=width || d.Height!=height || d.MipLevels!=1 || d.ArraySize!=1 ||
        d.SampleDesc.Count!=1 || d.Format!=format || !(d.BindFlags&D3D11_BIND_SHADER_RESOURCE)) return nullptr;
    return view;
}

static unsigned Fields80(ID3D11DeviceContext* inner,uintptr_t base,ShaderViews& views,
    bool ambient,bool sky,bool ibl)
{
    if (!base || !inner) return 0;
    const auto enabled=[base](uintptr_t rva){return *reinterpret_cast<const unsigned*>(base+rva)==1;};
    if (!enabled(0x2319d0) || !enabled(0x63bea0)) return 0;
    ComPtr<ID3D11Device> device;
    inner->GetDevice(&device);
    if (!device) return 0;
    unsigned flags=0;
    // ENB +D9F2A selects the final 32x32 HDR sky blur only with IBL enabled.
    if (ibl && enabled(0x63b578)) {
        views[iblIndex]=FieldView80(base,0x4424f0,device.Get(),DXGI_FORMAT_R11G11B10_FLOAT,32,32);
        if (views[iblIndex]) flags|=65536;
    }
    // Never project a full-screen history into a shadow pass, partial viewport
    // or a different dynamic-resolution viewport.
    D3D11_VIEWPORT vp{};
    UINT count=1;
    inner->RSGetViewports(&count,&vp);
    if (count!=1 || vp.TopLeftX!=0 || vp.TopLeftY!=0 ||
        !(vp.Width>=64 && vp.Width<=16384 && vp.Height>=64 && vp.Height<=16384)) return flags;
    const UINT w=static_cast<UINT>(vp.Width),h=static_cast<UINT>(vp.Height);
    if (float(w)!=vp.Width || float(h)!=vp.Height) return flags;
    if (ambient && enabled(0x63b558)) {
        views[ambientIndex]=FieldView80(base,0x442948,device.Get(),DXGI_FORMAT_R8G8B8A8_SNORM,w,h);
        if (views[ambientIndex]) flags|=16384;
    }
    // +D9F04 checks the per-scene gate in addition to global Skylighting.
    if (sky && enabled(0x63b58c) && enabled(0x63b394)) {
        views[enbSkyIndex]=FieldView80(base,0x442978,device.Get(),DXGI_FORMAT_R8G8B8A8_UNORM,w,h);
        if (views[enbSkyIndex]) flags|=32768;
    }
    return flags;
}
