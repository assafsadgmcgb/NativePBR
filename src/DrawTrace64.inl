// Included inside MaterialBinding's anonymous namespace. Enabled only for filtered QA runs.
using IndexedDraw = void (STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
PatchFunction patchDrawSlot{};
std::atomic<IndexedDraw> previousIndexedDraw{};
std::atomic<ID3D11DeviceContext*> observedContext{};
thread_local bool traceThisMaterial{}, traceLampLights{};
thread_local std::uint32_t traceTechnique{},traceHistory90{};
thread_local bool traceScreen90{};
thread_local std::string tracedMask;
thread_local char ownerId[33]{};
thread_local ID3D11PixelShader* traceRecord{};
thread_local ID3D11PixelShader* traceAtSetup{};

template <class Visitor>
void ReadTraceBuffer(ID3D11DeviceContext* context,ID3D11Buffer* source,UINT minimum,Visitor visitor)
{
    if (!source) return;
    D3D11_BUFFER_DESC desc{};
    source->GetDesc(&desc);
    if (desc.ByteWidth<minimum) return;
    desc.Usage=D3D11_USAGE_STAGING; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    desc.BindFlags=desc.MiscFlags=desc.StructureByteStride=0;
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    ComPtr<ID3D11Buffer> staging;
    if (FAILED(device->CreateBuffer(&desc,nullptr,&staging))) return;
    context->CopyResource(staging.Get(),source);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped))) {
        visitor(static_cast<const float*>(mapped.pData));
        context->Unmap(staging.Get(),0);
    }
}
#include "TraceCube67.inl"
void STDMETHODCALLTYPE TraceIndexedDraw(ID3D11DeviceContext* context, UINT count, UINT first, INT base)
{
    const auto next = previousIndexedDraw.load();
    if (context == observedContext.load() && traceThisMaterial) {
        static thread_local unsigned samples{};
        static thread_local std::unordered_map<std::string, ULONGLONG> timers;
        if (samples >= 800) { next(context,count,first,base); return; }
        auto& last = timers[tracedMask + "|" + std::to_string(traceTechnique) + "|" + std::to_string(count)];
        const auto now = GetTickCount64();
        static const bool soak85 = GetEnvironmentVariableW(L"NP85_SOAK",nullptr,0)!=0;
        if (!last || now - last >= (soak85 ? 32000u : 900u)) {
            ++samples; TraceCube67(context,count,samples);
            last = now;
            ComPtr<ID3D11PixelShader> ps;
            context->PSGetShader(&ps, nullptr, nullptr);
            std::array<unsigned char,16> id{};
            UINT length = sizeof(id);
            char hex[33] = "unknown";
            if (ps && SUCCEEDED(ps->GetPrivateData(shaderIdTag, &length, id.data())) && length == sizeof(id))
                for (size_t i=0;i<id.size();++i) std::snprintf(hex+2*i,3,"%02x",id[i]);
            ComPtr<ID3D11Buffer> geometry, provider;
            context->PSGetConstantBuffers(2,1,&geometry);
            context->PSGetConstantBuffers(13,1,&provider);
            D3D11_BUFFER_DESC cb{}, lamp{};
            if (geometry) geometry->GetDesc(&cb);
            if (provider) provider->GetDesc(&lamp);
            float fade = -1.f, lightCount = -1.f;
            // b2 at c3 and c29 are verified only on our own Skyrim PS variants.
            const bool ours = ShaderIsOurs(ps.Get());
            float envScale=-1.f,extra=-1.f;
            unsigned shadowChannels=0,cacheEntries=0;
            if (ours) {
                ComPtr<ID3D11Buffer> material;
                context->PSGetConstantBuffers(1,1,&material);
                ReadTraceBuffer(context,material.Get(),48,[&](const float* v){envScale=v[8];});
                ReadTraceBuffer(context,geometry.Get(),480,[&](const float* v){fade=v[12];lightCount=v[116];});
            }
            if (traceLampLights && lamp.ByteWidth==5568)
                ReadTraceBuffer(context,provider.Get(),5568,[&](const float* v){
                    extra=v[0];
                    for (unsigned i=0;i<71;++i) {
                        const auto* weights=v+(130+i)*4;
                        if (weights[0]+weights[1]+weights[2]+weights[3]>0) ++shadowChannels;
                        if (v[(274+i)*4]>0) ++cacheEntries;
                    }
                });
            char line[1152]{};
            std::snprintf(line,sizeof(line),
                "Draw64: sample=%u tech=%08x record=%p setup=%p submitted=%p shader=%s pbr=%u indices=%u b2=%u b13=%u MaterialData.x=%.6f lightCount=%.1f bridge=%d extra=%.1f screenEntries=%u cacheEntries=%u EnvmapData.x=%.6f sourcePS=%s mask=%s ms=%llu\n",
                samples,traceTechnique,static_cast<void*>(traceRecord),static_cast<void*>(traceAtSetup),
                static_cast<void*>(ps.Get()),hex,ours?1u:0u,count,cb.ByteWidth,lamp.ByteWidth,fade,lightCount,traceLampLights,extra,shadowChannels,cacheEntries,envScale,ownerId,tracedMask.c_str(),now);
            logMessage(line);
            std::snprintf(line,sizeof(line),"Auto90 sample=%u tech=%08x target=%d screen=%d bridge=%d reject=%u\n",
                samples,traceTechnique,IsScreenTechnique90(traceTechnique),traceScreen90,traceLampLights,traceHistory90);
            logMessage(line);
        }
    }
    next(context,count,first,base);
}
void ArmDrawTrace(ID3D11DeviceContext* context, std::string_view mask, std::uint32_t tech,
    ID3D11PixelShader* record, ID3D11PixelShader* setup)
{
    if (!traceLightBindings || !traceMaterial[0] || (std::string_view(traceMaterial)=="@named" ? MaskLayoutFromPath(mask)==MaskLayout::none : mask.find(traceMaterial)==mask.npos) || !patchDrawSlot) return;
    if (!observedContext.load()) {
        auto** table=*reinterpret_cast<void***>(context);
        const auto next=reinterpret_cast<IndexedDraw>(table[12]);
        IndexedDraw empty{};
        if (next && next!=TraceIndexedDraw && previousIndexedDraw.compare_exchange_strong(empty,next)) {
            if (patchDrawSlot(&table[12],reinterpret_cast<void*>(next),reinterpret_cast<void*>(TraceIndexedDraw)))
                observedContext.store(context);
            else previousIndexedDraw.store(nullptr);
        }
    }
    if (context==observedContext.load()) {
        std::array<unsigned char,16> id{};
        UINT length=sizeof(id);
        if (setup && SUCCEEDED(setup->GetPrivateData(shaderIdTag,&length,id.data())) && length==sizeof(id)) {
            for (size_t i=0;i<id.size();++i) std::snprintf(ownerId+2*i,3,"%02x",id[i]);
        } else std::snprintf(ownerId,sizeof(ownerId),"unknown");
        tracedMask.assign(mask); traceThisMaterial=true; traceLampLights=false;
        traceHistory90=0;traceScreen90=false;traceTechnique=tech;traceRecord=record;traceAtSetup=setup;
    }
}

