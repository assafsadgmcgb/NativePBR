// Private output only. Never hold a reference to the ENB input across draws.
struct Ggx75 {
    ComPtr<ID3D11DeviceContext> work;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11ShaderResourceView> view;
    std::array<ComPtr<ID3D11UnorderedAccessView>,5> outputs;
    std::array<ComPtr<ID3D11Buffer>,5> params;
    ID3D11Device* owner{};
    uintptr_t source{};
    ULONGLONG next{};
    unsigned updates{};

    bool Init(ID3D11Device* device)
    {
        if (FAILED(device->CreateDeferredContext(0,&work)) ||
            FAILED(device->CreateComputeShader(dynamicProbeEnbGgx,sizeof(dynamicProbeEnbGgx),nullptr,&shader))) return false;
        D3D11_SAMPLER_DESC sd{};
        sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD=D3D11_FLOAT32_MAX;
        sd.MaxAnisotropy=1;
        sd.ComparisonFunc=D3D11_COMPARISON_NEVER;
        if (FAILED(device->CreateSamplerState(&sd,&sampler))) return false;
        D3D11_TEXTURE2D_DESC td{64,64,5,6,DXGI_FORMAT_R16G16B16A16_FLOAT,{1,0},D3D11_USAGE_DEFAULT,
            D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,0,D3D11_RESOURCE_MISC_TEXTURECUBE};
        ComPtr<ID3D11Texture2D> cube;
        if (FAILED(device->CreateTexture2D(&td,nullptr,&cube))) return false;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=td.Format;
        srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURECUBE;
        srv.TextureCube.MipLevels=5;
        if (FAILED(device->CreateShaderResourceView(cube.Get(),&srv,&view))) return false;
        for (UINT i=0;i<5;++i) {
            D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
            u.Format=td.Format;
            u.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
            u.Texture2DArray={i,0,6};
            if (FAILED(device->CreateUnorderedAccessView(cube.Get(),&u,&outputs[i]))) return false;
            const float p[4]{0.f,float(i+1)/5.f,0.f,0.f};
            D3D11_SUBRESOURCE_DATA data{p,0,0};
            D3D11_BUFFER_DESC bd{16,D3D11_USAGE_IMMUTABLE,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
            if (FAILED(device->CreateBuffer(&bd,&data,&params[i]))) return false;
        }
        owner=device;
        return true;
    }

    bool Update(ID3D11DeviceContext* immediate, ID3D11ShaderResourceView* input)
    {
        work->CSSetShader(shader.Get(),nullptr,0);
        work->CSSetSamplers(0,1,sampler.GetAddressOf());
        work->CSSetShaderResources(2,1,&input);
        for (UINT i=0;i<5;++i) {
            work->CSSetConstantBuffers(0,1,params[i].GetAddressOf());
            work->CSSetUnorderedAccessViews(0,1,outputs[i].GetAddressOf(),nullptr);
            UINT groups=((64u>>i)+7)/8;
            work->Dispatch(groups,groups,6);
        }
        ComPtr<ID3D11CommandList> commands;
        if (FAILED(work->FinishCommandList(FALSE,&commands))) return false;
        immediate->ExecuteCommandList(commands.Get(),TRUE);
        ++updates;
        return true;
    }
};

static thread_local Ggx75 ggx75;
static ID3D11ShaderResourceView* Filter75(ID3D11DeviceContext* immediate, ID3D11ShaderResourceView* input)
{
    if (!immediate || !input || immediate->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) return nullptr;
    ComPtr<ID3D11Device> device,owner;
    immediate->GetDevice(&device);
    input->GetDevice(&owner);
    if (!device || device.Get()!=owner.Get()) return nullptr;
    auto& g=ggx75;
    auto now=GetTickCount64();
    if (!g.owner && now<g.next) return nullptr;
    if (g.owner!=device.Get()) {
        g={};
        if (!g.Init(device.Get())) {
            g={}; g.next=now+5000;
            return nullptr;
        }
    }
    if (g.source!=reinterpret_cast<uintptr_t>(input) || now>=g.next) {
        if (!g.Update(immediate,input)) {
            g={}; g.next=now+5000;
            return nullptr;
        }
        g.source=reinterpret_cast<uintptr_t>(input);
        g.next=now+100;
    }
    return g.view.Get();
}
