// Immediate-context observers for SkyrimSE 1.5.97, verified ENB 0.505 only.
// No borrowed ENB resource survives a draw. Snapshot output is plugin-owned.
namespace History99 {
using Draw = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*,UINT,UINT);
std::atomic<Draw> originalDraw{};
std::atomic<IndexedDraw> originalIndexed{};
std::atomic<ID3D11DeviceContext*> target{};
uintptr_t module{};
UINT enbBytes{},gameBytes{};
UINT ImageBytes(uintptr_t base){
    auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if(!base || dos->e_magic!=IMAGE_DOS_SIGNATURE)return 0;
    auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    return nt->Signature==IMAGE_NT_SIGNATURE ? nt->OptionalHeader.SizeOfImage : 0;
}
UINT Frame() { // Address Library 524998, BSGraphics::State::frameCount
    return *reinterpret_cast<const UINT*>(gameBase+0x302c8dc);
}
#include "Timer99.inl"
struct State {
    SnapshotTimer99 timer;
    ComPtr<ID3D11DeviceContext> work;
    ComPtr<ID3D11ComputeShader> shader;
    ShaderView color,geometry,sceneColor;
    ComPtr<ID3D11UnorderedAccessView> outColor,outGeometry,outScene;
    UINT width{},height{},frame{},source{},aoFrame{},skyFrame{},skyTintFrame{};
    bool valid{},seen{},ao{},sky{},tint{},needed{};
    ULONGLONG last{};
    std::uintptr_t depthResource{};
    UINT resourceEpoch{};
    // Resource dimensions alone cannot identify a scaled render inside a full-size allocation.
    UINT requestedFrame{};
    float requestedWidth{}, requestedHeight{};
    bool sourceRejected{};
    void Request(UINT f, UINT count, const D3D11_VIEWPORT& vp) {
        if(!needed || requestedFrame!=f) {
            requestedFrame=f;
            requestedWidth=vp.Width;
            requestedHeight=vp.Height;
        }
        if(count!=1 || vp.TopLeftX!=0 || vp.TopLeftY!=0 ||
           vp.Width!=requestedWidth || vp.Height!=requestedHeight)
            requestedWidth=requestedHeight=0; // conflicting passes: fail closed for this frame
        needed=true;
    }
    bool Init(ID3D11Device* device,UINT w,UINT h) {
        if(width==w && height==h && color && geometry && sceneColor)return true;
        valid=false;
        width=height=0;
        color.Reset();geometry.Reset();outColor.Reset();outGeometry.Reset();sceneColor.Reset();outScene.Reset();
        if(!work && FAILED(device->CreateDeferredContext(0,&work)))return false;
        if(!shader && FAILED(device->CreateComputeShader(snapshot99,sizeof(snapshot99),nullptr,&shader)))return false;
        auto create=[&](DXGI_FORMAT fmt,ShaderView& view,ComPtr<ID3D11UnorderedAccessView>& output){
            D3D11_TEXTURE2D_DESC td{w,h,1,1,fmt,{1,0},D3D11_USAGE_DEFAULT,
                D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,0,0};
            ComPtr<ID3D11Texture2D> t;
            return SUCCEEDED(device->CreateTexture2D(&td,nullptr,&t)) &&
                SUCCEEDED(device->CreateShaderResourceView(t.Get(),nullptr,&view)) &&
                SUCCEEDED(device->CreateUnorderedAccessView(t.Get(),nullptr,&output));
        };
        if(!create(DXGI_FORMAT_R16G16B16A16_FLOAT,color,outColor)||
           !create(DXGI_FORMAT_R32G32_FLOAT,geometry,outGeometry)||!create(DXGI_FORMAT_R16G16B16A16_FLOAT,sceneColor,outScene))return false;
        width=w;height=h;return true;
    }
    bool Capture(ID3D11DeviceContext* c) {
        ShaderView in[4];
        constexpr UINT slots[]={6,2,3,0};
        UINT w=0,h=0;
        for(int i=0;i<4;++i){
            c->PSGetShaderResources(slots[i],1,in[i].GetAddressOf());
            if(!in[i])return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};in[i]->GetDesc(&sd);
            if(sd.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || sd.Texture2D.MostDetailedMip)return false;
            static thread_local unsigned seenFormats{};
            if(!(seenFormats&(1u<<i)) && logMessage){
                seenFormats|=1u<<i;
                char buf[120];sprintf_s(buf,"NativePBR History99 t%u format=%u\n",slots[i],unsigned(sd.Format));logMessage(buf);
            }
            if(i==0 && sd.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT)return false;
            if(i==1 && sd.Format!=DXGI_FORMAT_R24_UNORM_X8_TYPELESS && sd.Format!=DXGI_FORMAT_R32_FLOAT)return false;
            if(i==3 && sd.Format!=DXGI_FORMAT_R11G11B10_FLOAT && sd.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT)return false;
            if(i==2 && sd.Format!=DXGI_FORMAT_R8G8B8A8_UNORM)return false;
            ComPtr<ID3D11Resource> r;in[i]->GetResource(&r);
            ComPtr<ID3D11Texture2D> t;if(FAILED(r.As(&t)))return false;
            D3D11_TEXTURE2D_DESC td{};t->GetDesc(&td);
            if(i==0){w=td.Width;h=td.Height;}
            if(i==1){
                auto id=reinterpret_cast<uintptr_t>(r.Get());
                if(id!=depthResource || width!=w || height!=h){
                    depthResource=id;
                    ++resourceEpoch;
                }
            }
            if(td.Width!=w||td.Height!=h||w<64||h<64||UINT64(w)*h>16777216)return false;
        }
        sourceRejected=requestedFrame!=frame || requestedWidth!=float(w) || requestedHeight!=float(h);
        if(sourceRejected)return false;
        ComPtr<ID3D11Buffer> cb;
        c->PSGetConstantBuffers(2,1,&cb);if(!cb)return false;
        D3D11_BUFFER_DESC bd{};cb->GetDesc(&bd);if(bd.ByteWidth<176)return false;
        ComPtr<ID3D11Device> device;c->GetDevice(&device);
        if(!Init(device.Get(),w,h))return false;
        ID3D11ShaderResourceView* inputs[]={in[0].Get(),in[1].Get(),in[2].Get(),in[3].Get()};
        ID3D11UnorderedAccessView* outputs[]={outColor.Get(),outGeometry.Get(),outScene.Get()};
        work->CSSetShader(shader.Get(),nullptr,0);
        work->CSSetConstantBuffers(0,1,cb.GetAddressOf());
        work->CSSetShaderResources(0,4,inputs);
        work->CSSetUnorderedAccessViews(0,3,outputs,nullptr);
        work->Dispatch((w+7)/8,(h+7)/8,1);
        ComPtr<ID3D11CommandList> list;
        if(FAILED(work->FinishCommandList(FALSE,&list)))return false;

        // QA only. A synchronous read is never used for regular rendering.
        static const bool metrics=GetEnvironmentVariableW(L"NATIVEPBR_QA_HYBRID99",nullptr,0)!=0;
        if(metrics)timer.Start(device.Get(),c,Frame());
        c->ExecuteCommandList(list.Get(),TRUE);
        if(metrics)timer.Stop(c);
        static thread_local unsigned sampled{};
        if(metrics && (sampled++%180)==0 && logMessage){
            ComPtr<ID3D11Resource> image;color->GetResource(&image);
            D3D11_TEXTURE2D_DESC read{w,h,1,1,DXGI_FORMAT_R16G16B16A16_FLOAT,{1,0},D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ};
            ComPtr<ID3D11Texture2D> staging;
            if(SUCCEEDED(device->CreateTexture2D(&read,nullptr,&staging))){
                c->CopyResource(staging.Get(),image.Get());
                D3D11_MAPPED_SUBRESOURCE m{};
                if(SUCCEEDED(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&m))){
                    unsigned nonzero=0;
                    for(UINT y=0;y<h;y++){
                        auto row=reinterpret_cast<const unsigned short*>(static_cast<const char*>(m.pData)+y*m.RowPitch);
                        for(UINT x=0;x<w;x++)nonzero+=row[4*x+3]!=0;
                    }
                    c->Unmap(staging.Get(),0);
                    char info[180];sprintf_s(info,"NativePBR History99 nonzero-alpha frame=%u %u/%u\n",Frame(),nonzero,w*h);
                    logMessage(info);
                }
            }
        }
        return true;
    }
};
thread_local State state;
void Trace(const char* tag,UINT a,UINT b){
    if(!logMessage)return;
    char line[200];sprintf_s(line,"NativePBR History99 %s frame=%u a=%u b=%u\n",tag,Frame(),a,b);
    logMessage(line);
}
bool Known(uintptr_t site){
    switch(site){
        case 0xd205a:case 0xcf2b9:case 0xd3d5a:case 0xd071a:case 0xe631c:case 0xdb2eb:return true;
        default:return false;
    }
}
// Wrappers such as the upscaler can sit between ENB and Direct3D.
uintptr_t PassSite(uintptr_t site){
    static const bool profiling=GetEnvironmentVariableW(L"NATIVEPBR_QA_HYBRID99",nullptr,0)!=0;
    static thread_local UINT direct{},walk{},hits{},last{};
    if(profiling && Frame()-last>=120){
        if(last && logMessage){
            char line[180];sprintf_s(line,"NativePBR History99 CPU window frames=%u direct=%u walks=%u matches=%u\n",Frame()-last,direct,walk,hits);
            logMessage(line);
        }
        direct=walk=hits=0;last=Frame();
    }
    if(Known(site)){if(profiling)++direct;return site;}
    // Direct game and ENB callers are not third-party D3D wrappers.
    // Keep stack resolution for injected DLLs and executable trampolines.
    if(site<enbBytes || site+module-gameBase<gameBytes)return 0;
    if(profiling)++walk;
    void* stack[16]{};
    const auto n=CaptureStackBackTrace(1,16,stack,nullptr);
    for(unsigned i=0;i<n;i++){
        const auto offset=reinterpret_cast<uintptr_t>(stack[i])-module;
        if(Known(offset)){if(profiling)++hits;return offset;}
    }
    return 0;
}
#include "QAFrameMask99.inl"
void STDMETHODCALLTYPE OnDraw(ID3D11DeviceContext* c,UINT n,UINT start){
    auto site=reinterpret_cast<uintptr_t>(_ReturnAddress())-module;
    originalDraw.load()(c,n,start);
    if(n!=6)return;
    static thread_local bool observed{};
    if(!observed){Trace("OnDraw6",c==target.load(),GetCurrentThreadId());observed=true;}
    if(c!=target.load())return;
    site=PassSite(site);
    auto& s=state;
    if(site==0xd205a){s.ao=true;s.aoFrame=Frame();}
    if(site==0xcf2b9){s.tint=true;s.skyTintFrame=Frame();}
    if(site==0xd3d5a){s.sky=true;s.skyFrame=Frame();}
    if(site==0xd3d5a || site==0xd071a){
        CaptureMask99(c,site==0xd3d5a);
        static thread_local unsigned maskFlags{};
        const unsigned bit=site==0xd3d5a?1:2;
        if(!(maskFlags&bit)){
            ComPtr<ID3D11BlendState> bs;float f[4];UINT sm;
            c->OMGetBlendState(&bs,f,&sm);
            D3D11_BLEND_DESC desc{};if(bs)bs->GetDesc(&desc);
            const auto rt=desc.RenderTarget[0];
            Trace(bit==1?"SkyMask":"LongMask",bs?rt.RenderTargetWriteMask:15,rt.BlendEnable);
            maskFlags|=bit;
        }
    }
}
void STDMETHODCALLTYPE OnIndexed(ID3D11DeviceContext* c,UINT n,UINT start,INT vertex){
    auto site=reinterpret_cast<uintptr_t>(_ReturnAddress())-module;
    originalIndexed.load()(c,n,start,vertex);
    if(n!=6)return;
    static thread_local bool observed{};
    if(!observed){Trace("OnIndexed6",c==target.load(),GetCurrentThreadId());observed=true;}
    if(c!=target.load())return;
    site=PassSite(site);
    auto& s=state;
    if(site==0xdb2eb){
        static thread_local bool composed{};
        if(!composed){Trace("compose",s.seen,s.needed);composed=true;}
    }
    if(site==0xe631c){
        if(!s.seen && !s.source)Trace("gameSSR",n,0);
        s.source=Frame();s.seen=true;
    }
    if(site==0xdb2eb){
        bool request=s.needed && s.seen && s.source==Frame();
        s.seen=s.needed=s.valid=false;
        if(request){
            s.frame=Frame();s.sourceRejected=false;s.valid=s.Capture(c);s.last=GetTickCount64();
            static thread_local unsigned samples{};
            if(samples++<3 || samples%600==0)Trace(s.valid?"snapshot":"rejected",s.width,s.height);
        }
    }
}
void Bind(ID3D11DeviceContext* c,uintptr_t base,ShaderViews& views,LightingValues& light,bool enabled){
    static const bool off=GetEnvironmentVariableW(L"NATIVEPBR_DISABLE_HISTORY99",nullptr,0)!=0;
    if(off||!base||!c||!patchDrawSlot)return;
    static std::once_flag once;
    std::call_once(once,[&]{
        auto** table=*reinterpret_cast<void***>(c);
        module=base;
        enbBytes=ImageBytes(base);
        gameBytes=ImageBytes(gameBase);
        if(logMessage){
            HMODULE owner{};char file[MAX_PATH]{};
            if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(table[12]),&owner) && GetModuleFileNameA(owner,file,MAX_PATH)){
                logMessage("NativePBR History99 DrawIndexed provider: ");logMessage(file);logMessage("\n");
            }
        }
        // The renderer can cache entry points before material setup. Observe
        // the same runtime calls through the local MinHook used by the QA probe.
        if(MH_Initialize()!=MH_OK)return;
        void* d=nullptr;void* indexed=nullptr;
        auto hrD=MH_CreateHook(table[13],reinterpret_cast<void*>(OnDraw),&d);
        auto hrI=MH_CreateHook(table[12],reinterpret_cast<void*>(OnIndexed),&indexed);
        Trace("create",hrD,hrI);
        if(hrD!=MH_OK||hrI!=MH_OK)return;
        originalDraw.store(reinterpret_cast<Draw>(d));
        originalIndexed.store(reinterpret_cast<IndexedDraw>(indexed));
        if(MH_QueueEnableHook(table[13])!=MH_OK||MH_QueueEnableHook(table[12])!=MH_OK||
           MH_ApplyQueued()!=MH_OK)return;
        target.store(c);Trace("attached",1,1);Trace("thread",GetCurrentThreadId(),0);
    });
    if(target.load()!=c)return;
    auto& s=state;
    const UINT frame=Frame();
    const UINT generation=RenderGeneration99(frame);
    static thread_local FieldAge99 ages[3];
    static thread_local unsigned lastStatus=~0u, previousGeneration{}, lastFrame{};
    static thread_local EnbTransition90 fieldTransition;
    const bool cut=previousGeneration!=generation;
    if(cut){s.valid=false; s.needed=false; previousGeneration=generation;}
    unsigned status=0;
    const auto field=[&](UINT index,UINT bit,UINT written,bool known){
        const UINT slot=index-ambientIndex;
        const bool active=bool(views[index]);
        auto age=ages[slot].Evaluate({frame,written,generation,
            reinterpret_cast<uintptr_t>(views[index].Get()),known,active});
        status|=unsigned(age)<<(4*slot);
        const bool usable=age==Age99::Current || (age==Age99::Previous && index!=enbSkyIndex);
        if(active && !usable){
            views[index].Reset();
            light[107]=float(unsigned(light[107])&~bit);
        }
        return age;
    };
    auto aoAge=field(ambientIndex,16384,s.aoFrame,s.ao);
    field(enbSkyIndex,32768,s.skyFrame,s.sky);
    field(iblIndex,65536,s.skyTintFrame,s.tint);
    light[108]=aoAge==Age99::Current ? 1.f:0.f;
    const auto now=GetTickCount64();
    // The fade must not split a multi-material draw batch when a timer tick
    // lands between two meshes. Expiry still uses real elapsed time.
    static thread_local UINT timedFrame{};
    static thread_local ULONGLONG time{};
    if(timedFrame!=frame || !time) { timedFrame=frame;time=now; }
    const unsigned reject=fieldTransition.Reject(time,generation,cut);
    const unsigned word=unsigned(light[107]);
    light[107]=float((word&0x1ffffu)|(std::max(reject,(word>>17)&127u)<<17));
    static const bool telemetry=GetEnvironmentVariableW(L"NATIVEPBR_QA_HYBRID99",nullptr,0)!=0;
    if(telemetry && logMessage && (cut || (frame!=lastFrame && (lastStatus!=status || frame-lastFrame>=120)))){
        char line[300];sprintf_s(line,"NativePBR E frame=%u gen=%u cut=%u age=%03x written=%u/%u/%u fields=%x trust=%u size=%ux%u formats=31/28/26\n",
            frame,generation,unsigned(cut),status,s.aoFrame,s.skyFrame,s.skyTintFrame,(unsigned(light[107])>>14)&7u,
            127u-(unsigned(light[107])>>17),s.width,s.height);
        logMessage(line);lastFrame=frame;lastStatus=status;
    }
    if(views[enbSkyIndex] && s.sky && s.skyFrame!=frame){
        views[enbSkyIndex].Reset();
        light[107]=float(unsigned(light[107])&~32768u);
    }
    static thread_local unsigned reported{};
    unsigned key=(light[108]>0?1u:0u)|(s.tint&&s.skyTintFrame==frame?2u:0u);
    if(!(reported&(1u<<key))){Trace("AOcurrent/IBLcurrent",key&1,key>>1);reported|=1u<<key;}
    const auto on=[base](UINT offset){return *reinterpret_cast<const unsigned*>(base+offset)==1;};
    static const bool qa=GetEnvironmentVariableW(L"NATIVEPBR_QA_HYBRID99",nullptr,0)!=0;
    if(qa){
        wchar_t mode[4]{};
        if(GetEnvironmentVariableW(L"NATIVEPBR_QA_SHOW99",mode,4)==1)light[110]=float(mode[0]-L'0');
    }
    if(!enabled || !on(0x2319d0) || !on(0x63bea0) || !on(0x63b5c4)){s.valid=s.needed=false;return;}
    static thread_local EnbTransition90 history;
    const UINT scene=UINT(on(0x63b45c)) | (UINT(on(0x63b394))<<1);
    static thread_local unsigned previousResource{};
    const bool replaced=previousResource!=s.resourceEpoch;
    previousResource=s.resourceEpoch;
    const bool stale=!s.valid || frame-s.frame!=1 || now-s.last>250;
    light[109]=0;
    light[111]=1.f-float(history.Reject(time,scene|(generation<<2),stale||replaced||on(0x427cb0)))/127.f;
    if(telemetry && replaced)Trace("depth epoch",s.resourceEpoch,generation);
    D3D11_VIEWPORT vp{};UINT count=1;c->RSGetViewports(&count,&vp);
    s.Request(frame,count,vp);
    static thread_local bool stateLogged{};
    if(!stateLogged){Trace("enabled",s.valid,s.seen);stateLogged=true;}
    if(stale)return;

    if(count!=1 || vp.TopLeftX!=0 || vp.TopLeftY!=0 || vp.Width!=float(s.width)||vp.Height!=float(s.height))return;
    if(light[111]<=0)return;
    views[23]=s.color;views[24]=s.geometry;views[25]=s.sceneColor;
    light[109]=1;

    static thread_local bool shown{};
    if(!shown){Trace("bound",s.width,s.height);shown=true;}
    static thread_local bool debugReported{};
    if(qa && light[110]>0 && !debugReported){Trace("debug trust",unsigned(light[111]*127),frame-s.frame);debugReported=true;}
}
}

