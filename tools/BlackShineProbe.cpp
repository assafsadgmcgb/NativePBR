#pragma warning(push)
#pragma warning(disable:4715) // Renamed mains do not get an implicit return.
#define wmain NativePbrSharedMaterialProbeMain
#include "MaterialProbe.cpp"
#undef wmain
#pragma warning(pop)

namespace
{
    using Word = std::array<std::uint32_t, 4>;

    struct Wet
    {
        float moisture=0, absorption=0, film=0, fuzz=0, coat=0, flow=0;
        bool enabled=false, independent=false;
        bool separateVertexAO=false;
        float removeVertexAO=0, microShadow=0;
    };

    void TuneIndirect(Fixture& fixture, UINT layout, UINT debug, Color grades, bool encode, bool useScene,
        float sceneEV, bool extended, Wet wet)
    {
        constexpr UINT liveLighting=1024, encodeScene=256, sceneEnvironment=512, extendedSurface=1u<<31;
        std::array<Word,27> data{};
        data[0]={0x4E504252, layout, liveLighting | (encode?encodeScene:0u) | (useScene?sceneEnvironment:0u) |
            (extended?extendedSurface:0u) | ((debug&15u)<<26) | (wet.enabled?32768u|65536u:0u) |
            (wet.separateVertexAO?1u<<25:0u),0};
        data[1]=std::bit_cast<Word>(Color{sceneEV,1,0,1});
        data[2]=std::bit_cast<Word>(Color{0,1,1,1});
        data[3]=std::bit_cast<Word>(Color{wet.microShadow,wet.removeVertexAO,wet.moisture,wet.flow});
        data[4]=std::bit_cast<Word>(Color{wet.fuzz,0,.45f,0});
        data[5]=std::bit_cast<Word>(Color{1,0.04f,wet.coat,.24f});
        data[11]=std::bit_cast<Word>(Color{0,0,0,1});
        data[12]=std::bit_cast<Word>(Color{0,0,0,(extended&&debug>15u?static_cast<float>(debug):0.f)});
        data[14]=std::bit_cast<Word>(Color{0,0,wet.film,0});
        data[15]=std::bit_cast<Word>(Color{.10f,wet.absorption,0,1});
        if(wet.independent) grades[2]=1;
        data[26]=std::bit_cast<Word>(grades);
        const D3D11_BUFFER_DESC desc{sizeof(data),D3D11_USAGE_IMMUTABLE,D3D11_BIND_SHADER_RESOURCE};
        const D3D11_SUBRESOURCE_DATA initial{data.data(),0,0};
        ComPtr<ID3D11Buffer> buffer;
        Check(fixture.device->CreateBuffer(&desc,&initial,&buffer),"Create graded material state");
        D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
        viewDesc.Format=DXGI_FORMAT_R32G32B32A32_UINT;
        viewDesc.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        viewDesc.Buffer.NumElements=static_cast<UINT>(data.size());
        ComPtr<ID3D11ShaderResourceView> view;
        Check(fixture.device->CreateShaderResourceView(buffer.Get(),&viewDesc,&view),"Create graded state view");
        fixture.context->PSSetShaderResources(122,1,view.GetAddressOf());
    }

    Color Decode(Color c)
    {
        for (size_t i=0;i<3;++i) {
            const float v=c[i];
            c[i]=v>=1.f?1.f+(v-1.f)*(2.4f/1.055f):
                v<=.04045f?v/12.92f:std::pow((v+.055f)/1.055f,2.4f);
        }
        return c;
    }

    Color Scale(Color c,float factor) { for(size_t i=0;i<3;++i)c[i]*=factor; return c; }
    Color Sum(Color a,Color b) { for(size_t i=0;i<3;++i)a[i]+=b[i]; return a; }

    void RunBlackShine(const wchar_t* vs,const wchar_t* oldPath,const wchar_t* newPath)
    {
        Fixture fixture(vs,false);
        const auto old=fixture.Shader(oldPath),candidate=fixture.Shader(newPath);
        fixture.ambientLevel=.18f;
        fixture.environment=fixture.Cube(2,1.35f,1.f,1.35f);
        fixture.SetLightingClamps(16.f,16.f);
        const auto mask=[&](float metallic,float ao){
            const Color c{.35f,metallic,ao,1};
            return fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT,c.data(),sizeof(c),1);
        };
        const auto dielectric=mask(0,1),metal=mask(1,1),occluded=mask(1,0);
        const auto legacy=fixture.Mask(255,80,0,true);
        const auto draw=[&](ID3D11PixelShader* shader,UINT debug,Color grade={},ID3D11ShaderResourceView* material=nullptr,
            bool encode=false,float direct=0,bool scene=false,float sceneEV=0,bool named=true,bool extended=true,
            Wet wet={}){
            if(!material) material=dielectric.Get();
            TuneIndirect(fixture,named?3u:0u,debug,grade,encode,scene,sceneEV,extended,wet);
            fixture.context->PSSetShaderResources(126,1,&material);
            return fixture.Draw(shader,named?material:legacy.Get(),direct,1);
        };
        const auto sample=[&](UINT view,Color grade={},ID3D11ShaderResourceView* m=nullptr){
            return draw(candidate.Get(),view,grade,m);
        };
        const Color grade{1,-1,0,0};
        const auto d0=Decode(sample(11)),s0=Decode(sample(6)),d1=Decode(sample(11,grade)),s1=Decode(sample(6,grade));
        Expect(d0[0]>.02f && s0[0]>.01f,"graded lobe fixture not lit");
        Expect(Near(d1,Scale(d0,2),.00025f),"+1 EV did not double diffuse");
        Expect(Near(s1,Scale(s0,.5f),.00025f),"-1 EV did not halve specular");
        Expect(Near(sample(11,{0,-2,0,0}),sample(11),.000001f),"specular grade altered diffuse");
        Expect(Near(sample(6,{2,0,0,0}),sample(6),.000001f),"diffuse grade altered specular");
        Expect(Near(sample(22,grade),Sum(d1,s1),.0003f),"graded aggregate differs from lobes");
        Expect(Near(Decode(sample(13,grade)),Scale(Decode(sample(13)),.5f),.00025f),"static diagnostic differs");
        Expect(Near(Decode(sample(14,grade)),Scale(Decode(sample(14)),.5f),.00025f),"dynamic diagnostic differs");
        Expect(Near(sample(22,{200,-200,0,0}),sample(22,{4,-4,0,0}),.00001f),"grade clamp exceeded");
        Expect(Near(sample(22,{1,-1,0,-1000}),sample(22,grade),.000001f),"reserved grade word active");
        Expect(Near(sample(11,{4,0,0,0},metal.Get()),{0,0,0,1},.00001f),"pure metal acquired diffuse floor");
        Expect(Near(sample(6,{0,4,0,0},occluded.Get()),{0,0,0,1},.00001f),"zero AO acquired specular floor");
        Expect(Near(draw(candidate.Get(),5,grade,metal.Get(),false,.1f),
            draw(candidate.Get(),5,{},metal.Get(),false,.1f),.000001f),"grade altered direct specular");
        const auto total0=sample(22),total1=sample(22,grade);
        Expect(Near(Sum(draw(candidate.Get(),22,{},nullptr,false,.1f),total1),
            Sum(draw(candidate.Get(),22,grade,nullptr,false,.1f),total0),.00002f),"grade altered direct aggregate");
        Expect(Near(Decode(draw(candidate.Get(),23,grade,nullptr,true,0,false,1)),
            Scale(total1,2),.0003f),"grade changed exposure or sRGB conversion");
        for(bool encode:{false,true}) for(bool scene:{false,true})
            for(UINT view:{0u,6u,11u,13u,14u,19u,22u,23u,24u})
                for(auto* m:{dielectric.Get(),metal.Get()})
                    Expect(Near(draw(old.Get(),view,{},m,encode,.2f,scene),
                        draw(candidate.Get(),view,{},m,encode,.2f,scene),.000001f),"zero grade changed baseline");
        Expect(Near(draw(candidate.Get(),0,grade,nullptr,false,.2f,false,0,false),
            draw(candidate.Get(),0,{},nullptr,false,.2f,false,0,false),.000001f),"grade leaked into legacy path");
        Expect(Near(draw(candidate.Get(),0,grade,nullptr,true,.2f,false,0,true,false),
            draw(candidate.Get(),0,{},nullptr,true,.2f,false,0,true,false),.000001f),"grade leaked into non-extended path");
        const auto diagnostic=[&](UINT view,Wet state={},ID3D11ShaderResourceView* m=nullptr){
            return draw(candidate.Get(),view,{},m,false,.1f,false,0,true,true,state);
        };
        fixture.SetVertexShader("TintedVertex");
        const Wet separate{.separateVertexAO=true,.removeVertexAO=.5f};
        Expect(Near(diagnostic(25,separate),{.25f,.25f,.25f,1},.000001f),"raw vertex visibility is not authored max RGB");
        Expect(Near(diagnostic(26,separate),{.625f,.625f,.625f,1},.000001f),"applied vertex AO interpolation incorrect");
        Expect(Near(diagnostic(26),{1,1,1,1},.000001f),"disabled separate vertex AO diagnostic is not neutral");
        fixture.SetVertexShader("Main");
        fixture.sunDirection={1,0,0,0};
        const Wet micro{.microShadow=1};
        Expect(Near(diagnostic(27,micro,occluded.Get()),{.1f,.1f,.1f,1},.00001f),"micro-shadow diagnostic ignores texture AO");
        Expect(Near(diagnostic(27,micro),{1,1,1,1},.000001f) &&
            Near(diagnostic(27,{},occluded.Get()),{1,1,1,1},.000001f),"open or disabled micro-shadow diagnostic not neutral");
        const std::wstring_view variant(newPath);
        const bool basic=variant.find(L"\\Basic\\")!=variant.npos || variant.find(L"/Basic/")!=variant.npos;
        const bool dryVariant=variant.find(L"\\Dry\\")!=variant.npos || variant.find(L"/Dry/")!=variant.npos;
        if(!basic){
            fixture.sunDirection={0,0,1,0};
            const auto renderWet=[&](ID3D11PixelShader* shader,UINT view,Wet w,
                ID3D11ShaderResourceView* m=nullptr,float sun=0){
                return draw(shader,view,{},m,false,sun,false,0,true,true,w);
            };
            const auto c=[&](UINT view,Wet w,ID3D11ShaderResourceView* m=nullptr,float sun=0){
                return renderWet(candidate.Get(),view,w,m,sun);
            };
            const Wet dry{.enabled=true,.independent=true};
            const Wet noAbsorb{.moisture=1,.flow=.5f,.enabled=true,.independent=true};
            const Wet absorb{.moisture=1,.absorption=1,.enabled=true,.independent=true};
            const Wet film{.moisture=1,.film=1,.enabled=true,.independent=true};
            const Wet both{.moisture=1,.absorption=1,.film=1,.enabled=true,.independent=true};
            const Wet legacyWet{.moisture=1,.enabled=true};
            Expect(Near(c(12,legacyWet),renderWet(old.Get(),12,legacyWet),.000001f) &&
                c(12,legacyWet)[0]+.02f<c(12,dry)[0],"legacy wet roughness baseline changed");
            Expect(Near(c(22,noAbsorb,nullptr,.1f),c(22,dry,nullptr,.1f),.000001f),
                "wet with film and absorption disabled changed the material");
            Expect(Near(c(12,absorb),c(12,dry),.000001f) && Near(c(12,film),c(12,dry),.000001f),
                "independent wet controls changed substrate roughness");
            const auto diffuseDry=Decode(c(11,dry)),diffuseAbsorb=Decode(c(11,absorb));
            Expect(Near(diffuseAbsorb,Scale(diffuseDry,.72f),.00025f),"absorption-only did not darken indirect cloth");
            Expect(Near(c(5,absorb,nullptr,.1f),c(5,dry,nullptr,.1f),.000001f),
                "absorption-only changed direct specular");
            Expect(Near(c(22,absorb,metal.Get(),.1f),c(22,dry,metal.Get(),.1f),.000001f),
                "absorption-only affected pure metal");
            const float clothDry=c(22,dry,nullptr,.1f)[0],clothAbsorb=c(22,absorb,nullptr,.1f)[0];
            Expect(clothAbsorb+.01f<clothDry,"cloth absorption did not darken mixed direct and indirect lighting");
            const auto specFilm=c(5,film,nullptr,.1f);
            if(dryVariant){
                Expect(Near(specFilm,c(5,dry,nullptr,.1f),.000001f),"film leaked into Dry shader");
            }else{
                Expect(specFilm[0]>c(5,dry,nullptr,.1f)[0]+.01f,"film-only did not add a highlight");
                Expect(Near(specFilm,c(5,both,nullptr,.1f),.000001f),"absorption changed the outer film highlight");
                Expect(Near(Decode(c(11,both)),Scale(Decode(c(11,film)),.72f),.00025f),
                    "film altered absorption ratio of the layer beneath it");
                const Wet varnish{.coat=.65f,.enabled=true,.independent=true};
                const Wet wetVarnish{.moisture=1,.absorption=1,.film=1,.coat=.65f,.enabled=true,.independent=true};
                Expect(!Near(c(22,varnish,nullptr,.1f),c(22,wetVarnish,nullptr,.1f),.001f),
                    "wet varnish did not retain a separately responding film");
                Expect(c(11,wetVarnish)[0]<c(11,both)[0],"clearcoat did not attenuate the base beneath film");
            }
            fixture.SetVertexShader("GrazingView");
            const Wet dryFuzz{.fuzz=1,.enabled=true,.independent=true};
            const Wet wetFuzz{.moisture=1,.fuzz=1,.enabled=true,.independent=true};
            Expect(!Near(c(22,dryFuzz,nullptr,.1f),c(22,dry,nullptr,.1f),.00001f),"dry fabric sheen absent");
            Expect(Near(c(22,wetFuzz,nullptr,.1f),c(22,noAbsorb,nullptr,.1f),.000001f),"full moisture did not suppress fabric sheen");
            fixture.SetVertexShader("Main");
            std::printf("wet cloth linear indirect diffuse R %.8f -> %.8f; wet metal unchanged; film-only direct R %.8f\n",
                diffuseDry[0],diffuseAbsorb[0],Decode(specFilm)[0]);
        }
        fixture.ambientLevel=0;
        Expect(Near(draw(candidate.Get(),22,{4,4,0,0},metal.Get(),false,0,true),
            {0,0,0,1},.00001f),"unlit scene acquired a brightness floor");
        std::printf("linear indirect diffuse R %.8f -> %.8f; specular R %.8f -> %.8f\n",d0[0],d1[0],s0[0],s1[0]);
        std::puts("Black/shine independent-lobe regression passed");
    }
}

int wmain(int argc,wchar_t** argv)
{
    if(argc!=4){std::fputs("Usage: BlackShineProbe MaterialProbeVS.hlsl BASELINE.cso CANDIDATE.cso\n",stderr);return 1;}
    try{RunBlackShine(argv[1],argv[2],argv[3]);return 0;}
    catch(const std::exception& error){std::fprintf(stderr,"FAIL: %s\n",error.what());return 2;}
}
