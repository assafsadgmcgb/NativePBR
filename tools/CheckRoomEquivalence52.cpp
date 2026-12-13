#pragma warning(push)
#pragma warning(disable:4715)
#define wmain NativePbrSharedMaterialProbeMain
#include "MaterialProbe.cpp"
#undef wmain
#pragma warning(pop)

namespace
{
    void CheckRoomEquivalence(const wchar_t* vs,const wchar_t* oldPath,const wchar_t* newPath)
    {
        Fixture fixture(vs,false);
        const auto baseline=fixture.Shader(oldPath),candidate=fixture.Shader(newPath);
        fixture.ambientLevel=.22f;
        fixture.environment=fixture.Cube(4,.14f,.64f,.18f,{.8f,.9f,1,1});
        fixture.SetVertexShader("GrazingView");
        fixture.SetLightingClamps(12.f,12.f);
        const auto redRoom=fixture.Cube(4,.05f,.46f,1.1f,{1,.17f,.1f,1});
        const auto blueRoom=fixture.Cube(4,.07f,.18f,1.4f,{.12f,.34f,1,1});
        const auto skyProbe=fixture.Cube(4,.17f,.7f,.48f,{.58f,.72f,1,1});
        const auto sceneProbe=fixture.Cube(4,.07f,.8f,.45f,{.78f,.9f,1,1},.46f);
        ID3D11ShaderResourceView* rooms[]{redRoom.Get(),blueRoom.Get()};
        fixture.context->PSSetShaderResources(107,2,rooms);
        fixture.context->PSSetShaderResources(120,1,sceneProbe.GetAddressOf());
        fixture.context->PSSetShaderResources(112,1,skyProbe.GetAddressOf());
        std::array<Color,43> frameData{};
        constexpr Color firstMin{100,-50,-8,1}, firstMax{210,50,8,16};
        constexpr Color secondMin{170,-50,-8,1}, secondMax{270,50,8,12};
        const auto setWorld=[&](float x){
            frameData[40][0]=x;
            fixture.context->UpdateSubresource(fixture.frame.Get(),0,nullptr,frameData.data(),0,0);
        };
        const auto maskMap=[&](float rough,float metal){
            const Color rgba{rough,metal,.88f,.68f};
            return fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT,rgba.data(),sizeof(rgba),1);
        };
        const auto cases=std::array{maskMap(.16f,0),maskMap(.35f,.42f),maskMap(.72f,1.f)};
        const auto settings=[&](UINT mode,UINT roomMask,UINT view,float strength,bool overlays){
            constexpr UINT lightingExt=1u<<16, surface=1u<<15, dynamic=1u<<14, extended=1u<<31;
            const float coat=(mode&1)!=0 ? .66f : 0.f, wet=(mode&2)!=0 ? .85f : 0.f;
            const float sky=overlays ? .47f : 0.f;
            fixture.Tune({0,1,0,1},{0,1,1,1},0,1,extended|lightingExt|surface|(overlays?dynamic:0u),
                wet,0,{0,0,0,overlays?.51f:0.f},{.78f,.04f,coat,.24f},{},{},{},3,
                {},0,{0,0,0,1},0,{0,0,0,static_cast<float>(view)}, {},
                {0,sky,wet>0?1.f:0.f,0},{.09f,.42f,0,1},
                {0,0,sky,strength},firstMin,firstMax,secondMin,secondMax,
                {0,static_cast<float>(roomMask|((roomMask&1u)?16u:0u)|((roomMask&2u)?512u:0u)),0,0});
        };
        const auto draw=[&](ID3D11PixelShader* shader,ID3D11ShaderResourceView* mask){
            fixture.context->PSSetShaderResources(126,1,&mask);
            return fixture.Draw(shader,mask,.1f,1);
        };
        unsigned checked=0;
        float maxDifference=0;
        for(bool overlays:{false,true}) for(UINT layer:{0u,1u,2u,3u}){
            for(UINT roomMask:{0u,1u,2u,3u}) for(float position:{92.f,100.f,106.f,148.f,170.f,176.f,190.f,205.f,210.f,257.f,270.f,276.f}){
                setWorld(position);
                for(UINT view:{6u,11u,13u,14u,19u,22u}){
                    settings(layer,roomMask,view,.82f,overlays);
                    for(const auto& mask:cases){
                        const auto old=draw(baseline.Get(),mask.Get()),next=draw(candidate.Get(),mask.Get());
                        for(std::size_t channel=0;channel<4;++channel)
                            maxDifference=std::max(maxDifference,std::abs(old[channel]-next[channel]));
                        Expect(Near(old,next,2e-6f),"Room layer/sky/dynamic equivalence failed");
                        ++checked;
                    }
                }
            }
        }
        setWorld(190);
        settings(0,3,13,.82f,false);
        const auto seam=draw(candidate.Get(),cases[0].Get());
        settings(0,0,13,.82f,false);
        const auto fallback=draw(candidate.Get(),cases[0].Get());
        Expect(!Near(seam,fallback,.01f),"Room fixture did not activate independent cubemaps");

        std::printf("room comparisons %u; max channel delta %.9g; active seam RGB %.6f/%.6f/%.6f, shared fallback %.6f/%.6f/%.6f\n",
            checked,maxDifference,seam[0],seam[1],seam[2],fallback[0],fallback[1],fallback[2]);

        if(GetEnvironmentVariableW(L"NATIVEPBR_ROOM_EQ_BENCH",nullptr,0)) {
            const auto time=[&](ID3D11PixelShader* shader,ID3D11ShaderResourceView* mask){
                fixture.context->PSSetShaderResources(126,1,&mask);
                fixture.Bind(shader,mask,.1f,1,false,false);
                fixture.context->Begin(fixture.timestamps.Get());
                fixture.context->End(fixture.startTime.Get());
                for(unsigned draw=0;draw<200;++draw) fixture.context->Draw(3,0);
                fixture.context->End(fixture.endTime.Get());
                fixture.context->End(fixture.timestamps.Get());
                const auto interval=fixture.Query<D3D11_QUERY_DATA_TIMESTAMP_DISJOINT>(fixture.timestamps.Get());
                const auto first=fixture.Query<UINT64>(fixture.startTime.Get());
                const auto last=fixture.Query<UINT64>(fixture.endTime.Get());
                Expect(!interval.Disjoint&&interval.Frequency&&first<last,"Invalid room performance sample");
                return 1000.0*static_cast<double>(last-first)/static_cast<double>(interval.Frequency);
            };
            for(UINT layers:{0u,3u}) for(UINT roomMask:{0u,3u}){
                settings(layers,roomMask,0,.82f,false);
                (void)time(baseline.Get(),cases[1].Get());
                (void)time(candidate.Get(),cases[1].Get());
                std::array<double,7> oldMs{},newMs{};
                for(std::size_t i=0;i<oldMs.size();++i){
                    if((i&1u)!=0){
                        newMs[i]=time(candidate.Get(),cases[1].Get());
                        oldMs[i]=time(baseline.Get(),cases[1].Get());
                    }else{
                        oldMs[i]=time(baseline.Get(),cases[1].Get());
                        newMs[i]=time(candidate.Get(),cases[1].Get());
                    }
                }
                std::sort(oldMs.begin(),oldMs.end()); std::sort(newMs.begin(),newMs.end());
                std::printf("WARP 200 draws layers=%u rooms=%u baseline=%.3f ms candidate=%.3f ms; ranges %.3f..%.3f / %.3f..%.3f\n",
                    layers,roomMask,oldMs[3],newMs[3],oldMs.front(),oldMs.back(),newMs.front(),newMs.back());
            }
        }
        std::puts("NativePBR 0.52 room reflection equivalence passed");
    }
}

int wmain(int argc,wchar_t** argv)
{
    if(argc!=4){std::fputs("Usage: RoomEquivalence52 MaterialProbeVS.hlsl BASELINE.cso CANDIDATE.cso\n",stderr);return 1;}
    try{CheckRoomEquivalence(argv[1],argv[2],argv[3]);return 0;}
    catch(const std::exception& ex){std::fprintf(stderr,"FAIL: %s\n",ex.what());return 2;}
}
