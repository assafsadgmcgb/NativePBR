#include "TraceSsil69.inl"
// Opt-in QA only. Confirm the sampled history, current resolve and SSIL sizes.
// The shipped lighting path never maps these resources.
static void TraceEnb68(ID3D11DeviceContext* inner, uintptr_t base, unsigned sample)
{
    auto viewAt = [base](uintptr_t rva) { return *reinterpret_cast<ID3D11ShaderResourceView* const*>(base+rva); };
    auto word = [base](uintptr_t rva) { return *reinterpret_cast<const unsigned*>(base+rva); };
    ComPtr<ID3D11ShaderResourceView> bound;
    inner->PSGetShaderResources(textureSlots[historyIndex], 1, &bound);
    char record[400];
    unsigned attached[3]{};
    for (unsigned i=0;i<3;i++) {
        ComPtr<ID3D11ShaderResourceView> v;
        inner->PSGetShaderResources(103+i,1,&v);
        const unsigned slots[]{0x442948u,0x442978u,0x4424f0u};
        attached[i]=v && v.Get()==viewAt(slots[i]) ? 1u:0u;
    }
    std::snprintf(record,sizeof(record),"Field80 sample=%u ambient=%u sky=%u ibl=%u skyScene=%u ao=%u ilOn=%u\n",
        sample,attached[0],attached[1],attached[2],word(0x63b394),word(0x63b558),word(0x231a88));
    logMessage(record);
    std::snprintf(record, sizeof(record),
        "Enb68 sample=%u history=%u adapt=%u exterior=%u il=%.5f ticks=%u time=%.4f reset=%u\n",
        sample, bound && bound.Get()==viewAt(0x4423a0) ? 1u : 0u, word(0x63b548), word(0x63b45c),
        EnbIndirectWeight(base), word(0x63b640)-word(0x63b660), std::bit_cast<float>(word(0x2319f0)), word(0x427cb0));
    logMessage(record);
    if (sample % 10 != 1) return;
    for (unsigned offset : {0x442370u,0x4423a0u,0x442278u,0x442290u,0x4422a8u,0x4421d0u,0x4428a0u,0x442948u,0x442978u,0x4424f0u}) {
        auto* view = viewAt(offset);
        if (!view) continue;
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        view->GetResource(&resource);
        if (!resource || FAILED(resource.As(&texture))) continue;
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        if (offset == 0x442948u) TraceSsil69(inner, texture.Get(), d, sample, word(0x63b558), word(0x231a88));
        float grey = -1.f;
        if (d.Width==1 && d.Height==1 && d.ArraySize==1 && d.MipLevels==1 && d.Format==DXGI_FORMAT_R32_FLOAT) {
            ComPtr<ID3D11Device> device;
            inner->GetDevice(&device);
            D3D11_TEXTURE2D_DESC stage{1,1,1,1,d.Format,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0};
            ComPtr<ID3D11Texture2D> target;
            if (SUCCEEDED(device->CreateTexture2D(&stage,nullptr,&target))) {
                inner->CopyResource(target.Get(),texture.Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(inner->Map(target.Get(),0,D3D11_MAP_READ,0,&mapped))) {
                    std::memcpy(&grey,mapped.pData,sizeof(grey));
                    inner->Unmap(target.Get(),0);
                }
            }
        }
        std::snprintf(record,sizeof(record),"Pass68 sample=%u rva=%x size=%ux%u fmt=%u grey=%.8f\n",
            sample,offset,d.Width,d.Height,d.Format,grey);
        logMessage(record);
    }
}
