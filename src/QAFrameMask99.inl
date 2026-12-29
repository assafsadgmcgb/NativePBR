// QA only. Two writes to the same ENB target, sampled on the same renderer frame.
void CaptureMask99(ID3D11DeviceContext* c, bool sky) {
    static const bool enabled=GetEnvironmentVariableW(L"NATIVEPBR_QA_MASK99",nullptr,0)!=0;
    if(!enabled || !logMessage)return;
    static thread_local unsigned saved[2]{};
    wchar_t mark[8]{};
    if(!GetEnvironmentVariableW(L"NATIVEPBR_QA_FRAME99",mark,8))return;
    unsigned tick=wcstoul(mark,nullptr,10);
    if((tick!=14 && tick!=54 && tick!=114) || saved[sky]==tick)return;
    saved[sky]=tick;
    ComPtr<ID3D11RenderTargetView> view;
    c->OMGetRenderTargets(1,&view,nullptr);
    if(!view)return;
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    if(FAILED(resource.As(&texture)))return;
    D3D11_TEXTURE2D_DESC td{};texture->GetDesc(&td);
    if(td.Format!=DXGI_FORMAT_R8G8B8A8_UNORM || td.SampleDesc.Count!=1 ||
       td.ArraySize!=1 || td.MipLevels!=1 || UINT64(td.Width)*td.Height>16777216)return;
    ComPtr<ID3D11BlendState> bs;float factor[4]{};UINT samples{};
    c->OMGetBlendState(&bs,factor,&samples);
    D3D11_BLEND_DESC bd{};if(bs)bs->GetDesc(&bd);
    auto& rt=bd.RenderTarget[0];
    char line[512];
    sprintf_s(line,"Mask99 tick=%u stage=%s frame=%u rtv=%p resource=%p size=%ux%u mask=%u blend=%u src=%u dst=%u op=%u alpha=%u/%u/%u factor=%.3f/%.3f/%.3f/%.3f\n",
        tick,sky?"Sky":"Long",Frame(),static_cast<void*>(view.Get()),static_cast<void*>(resource.Get()),td.Width,td.Height,
        bs?unsigned(rt.RenderTargetWriteMask):15u,unsigned(rt.BlendEnable),unsigned(rt.SrcBlend),unsigned(rt.DestBlend),unsigned(rt.BlendOp),
        unsigned(rt.SrcBlendAlpha),unsigned(rt.DestBlendAlpha),unsigned(rt.BlendOpAlpha),factor[0],factor[1],factor[2],factor[3]);
    logMessage(line);
    wchar_t path[2048]{};
    auto length=GetEnvironmentVariableW(L"NATIVEPBR_LOG",path,2048);
    if(!length||length>=2000)return;
    std::wstring file(path);
    file+=sky?L".sky.":L".long.";
    file+=std::to_wstring(tick)+L".rgba";
    ComPtr<ID3D11Device> device;c->GetDevice(&device);
    td.BindFlags=td.MiscFlags=0;
    td.Usage=D3D11_USAGE_STAGING;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> cpu;
    if(FAILED(device->CreateTexture2D(&td,nullptr,&cpu)))return;
    c->CopyResource(cpu.Get(),texture.Get());
    D3D11_MAPPED_SUBRESOURCE data{};
    if(FAILED(c->Map(cpu.Get(),0,D3D11_MAP_READ,0,&data)))return;
    FILE* stream{};
    if(!_wfopen_s(&stream,file.c_str(),L"wbx")){
        for(UINT y=0;y<td.Height;++y)
            fwrite(static_cast<const unsigned char*>(data.pData)+y*data.RowPitch,4,td.Width,stream);
        fclose(stream);
    }
    c->Unmap(cpu.Get(),0);
}
