// QA only. Keep raw signed channel statistics separate from any lighting interpretation.
static void TraceSsil69(ID3D11DeviceContext* inner, ID3D11Texture2D* texture,
    const D3D11_TEXTURE2D_DESC& d, unsigned sample, unsigned ao, unsigned il)
{
    if (ao != 1 || d.Format != DXGI_FORMAT_R8G8B8A8_SNORM || d.ArraySize != 1 ||
        d.SampleDesc.Count != 1 || d.Width < 16 || d.Height < 16) return;
    ComPtr<ID3D11Device> device, owner;
    inner->GetDevice(&device);
    texture->GetDevice(&owner);
    if (!device || owner.Get() != device.Get()) return;
    // A 32x32 tile at each of nine normalized screen positions.
    constexpr UINT side = 32;
    if (d.Width < side*3 || d.Height < side*3) return;
    D3D11_TEXTURE2D_DESC stage{side,side*9,1,1,d.Format,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
    ComPtr<ID3D11Texture2D> target;
    if (FAILED(device->CreateTexture2D(&stage,nullptr,&target))) return;
    for (UINT i=0; i<9; ++i) {
        const UINT x=d.Width*(1+i%3)/4-side/2, y=d.Height*(1+i/3)/4-side/2;
        const D3D11_BOX box{x,y,0,x+side,y+side,1};
        inner->CopySubresourceRegion(target.Get(),0,0,i*side,0,texture,0,&box);
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(inner->Map(target.Get(),0,D3D11_MAP_READ,0,&m))) return;
    int lo[4]{127,127,127,127}, hi[4]{-128,-128,-128,-128}, sum[4]{};
    unsigned hash=2166136261u;
    for (UINT y=0;y<side*9;++y) {
        auto* row=static_cast<const signed char*>(m.pData)+y*m.RowPitch;
        for (UINT x=0;x<side*4;++x) {
            const int c=x%4, v=row[x];
            lo[c]=std::min(lo[c],v);
            hi[c]=std::max(hi[c],v);
            sum[c]+=v;
            hash=(hash^static_cast<unsigned char>(v))*16777619u;
        }
    }
    inner->Unmap(target.Get(),0);
    char line[320];
    std::snprintf(line,sizeof(line),
        "Ssil69 sample=%u ao=%u il=%u hash=%08x n=9216 min=%d,%d,%d,%d max=%d,%d,%d,%d sum=%d,%d,%d,%d\n",
        sample,ao,il,hash,lo[0],lo[1],lo[2],lo[3],hi[0],hi[1],hi[2],hi[3],sum[0],sum[1],sum[2],sum[3]);
    logMessage(line);
}
