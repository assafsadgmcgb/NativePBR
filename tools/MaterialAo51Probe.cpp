#pragma warning(push)
#pragma warning(disable:4715)
#define wmain NativePbrSharedMaterialProbeMain
#include "MaterialProbe.cpp"
#undef wmain
#pragma warning(pop)

namespace
{
    Color LinearizeAoProbe(Color value)
    {
        for (std::size_t i=0; i<3; ++i) {
            const float s=value[i];
            value[i]=s>=1.f ? 1.f+(s-1.f)*(2.4f/1.055f) :
                s<=.04045f ? s/12.92f : std::pow((s+.055f)/1.055f,2.4f);
        }
        return value;
    }

    void MeasureAo51(const wchar_t* vs,const wchar_t* baseline,const wchar_t* candidate,bool basic)
    {
        Fixture fixture(vs,false);
        const auto old=fixture.Shader(baseline), next=fixture.Shader(candidate);
        fixture.ambientLevel=.22f;
        fixture.environment=fixture.Cube(2,.8f);
        fixture.SetLightingClamps(8.f,8.f);
        const auto tex=[&](Color c){return fixture.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT,c.data(),sizeof(c),1);};
        const auto draw=[&](ID3D11PixelShader* shader,Color texel,UINT view,float baked=0,
            float bent=0,UINT flags=0,float probeDiffuse=0,float direct=0) {
            const auto mask=tex(texel);
            fixture.Tune({0,1,0,1},{0,1,1,1},0,1,(1u<<31)|flags,0,0,{0,0,0,probeDiffuse},
                {.8f,.04f,0,0},{},{},{},3,{},0,{0,0,0,1},0,{0,0,0,static_cast<float>(view)},
                {},{bent,0,0,0},{},{0,baked,0,0});
            fixture.context->PSSetShaderResources(126,1,mask.GetAddressOf());
            return fixture.Draw(shader,mask.Get(),direct,1);
        };
        const auto sample=[&](Color mask,UINT view,float baked=0,float bent=0,UINT flags=0,float probeDiffuse=0) {
            return draw(next.Get(),mask,view,baked,bent,flags,probeDiffuse);
        };
        constexpr float eps=.00006f;
        unsigned matrix=0;
        Color exposedAo{};
        for(float roughness:{.10f,.42f,.85f}) for(float metallic:{0.f,.5f,1.f}) for(float ao:{0.f,.2f,.65f,1.f}){
            const Color in{roughness,metallic,ao,1}, open{roughness,metallic,1,1};
            for(UINT view:{6u,9u,10u,11u,12u,22u})
                Expect(Near(draw(old.Get(),in,view),sample(in,view),.000002f),"0.51 neutral AO path changed 0.50 bytes");
            const auto diffuse=LinearizeAoProbe(sample(in,11)), openDiffuse=LinearizeAoProbe(sample(open,11));
            const auto specular=LinearizeAoProbe(sample(in,6)), openSpecular=LinearizeAoProbe(sample(open,6));
            const auto rgbAO=sample(in,28);
            const float specAO=sample(in,10)[0];
            for(std::size_t channel=0;channel<3;++channel){
                Expect(std::abs(diffuse[channel]-openDiffuse[channel]*rgbAO[channel])<eps,
                    "debug28 RGB film differed from the actual diffuse AO");
                Expect(std::abs(specular[channel]-openSpecular[channel]*specAO)<eps,
                    "debug10 factor differed from rendering");
            }
            Expect(Near(draw(next.Get(),in,5,0,0,0,0,.2f),draw(next.Get(),open,5,0,0,0,0,.2f),eps),
                "indirect-only AO altered direct specular with micro shadow disabled");
            if(metallic==1.f) Expect(Near(diffuse,{0,0,0,1},eps),"pure metal acquired diffuse light");
            if(metallic==0.f && ao==.2f && roughness==.42f) exposedAo=rgbAO;
            ++matrix;
        }
        Expect(exposedAo[0]>exposedAo[1]+.02f && exposedAo[1]>=exposedAo[2] && exposedAo[2]>=.19999f,
            "debug28 collapsed RGB multibounce to a scalar");

        const auto normal=fixture.normal;
        const Color roughMetal{.12f,1,.35f,1},openMetal{.12f,1,1,1};
        fixture.normal=tex({.5f,.5f,.82f,1});
        const float effectiveTexture=sample(roughMetal,12)[0], effectiveBaked=sample(roughMetal,12,1)[0];
        Expect(std::abs(sample(roughMetal,3)[0]-.12f)<eps && effectiveTexture>effectiveBaked+.05f,
            "raw roughness, filtered roughness, and pre-baked variance were not distinguished");
        fixture.normal=tex({.8f,.5f,.9f,1});
        fixture.SetVertexShader("VaryingNormal");
        const float effectiveGeo=sample(roughMetal,12,1)[0];
        Expect(effectiveGeo>effectiveBaked+.05f,"baked texture variance disabled live geometry variance");
        for(float baked:{0.f,1.f}){
            const auto masked=LinearizeAoProbe(sample(roughMetal,6,baked));
            const auto open=LinearizeAoProbe(sample(openMetal,6,baked));
            const float specAO=sample(roughMetal,10,baked)[0];
            for(std::size_t channel=0;channel<3;++channel)
                Expect(std::abs(masked[channel]-open[channel]*specAO)<eps,
                    "debug10 and render used different roughness after geometry variance");
        }
        fixture.SetVertexShader("Main");
        fixture.normal=normal;

        if(!basic){
            const auto front=tex({.5f,.5f,1,1}), side=tex({.001f,.5f,0,1});
            const auto probe=fixture.Cube(2,.9f,.02f,.9f);
            fixture.context->PSSetShaderResources(120,1,probe.GetAddressOf());
            constexpr UINT dynamic=(1u<<14)|(1u<<16);
            const Color in{.3f,0,1,1};
            fixture.context->PSSetShaderResources(113,1,front.GetAddressOf());
            const auto frontUnused=sample(in,22,0,1,dynamic);
            const auto frontDiffuse=sample(in,11,0,1,dynamic,1);
            const auto oldDiffuse=draw(old.Get(),in,11,0,1,dynamic,1);
            fixture.context->PSSetShaderResources(113,1,side.GetAddressOf());
            const auto sideUnused=sample(in,22,0,1,dynamic);
            const auto sideDiffuse=sample(in,11,0,1,dynamic,1);
            const auto oldUnused=draw(old.Get(),in,22,0,1,dynamic);
            Expect(Near(frontUnused,sideUnused,.000002f) && Near(sideUnused,oldUnused,.000002f),
                "diffuse-disabled dynamic probe changed when bent direction was irrelevant");
            Expect(Near(frontDiffuse,oldDiffuse,eps) && frontDiffuse[0]>sideDiffuse[0]+.02f,
                "valid directional diffuse no longer follows the bent normal");
            const auto bentOnly=sample({.3f,1,0,1},20,0,1);
            Expect(bentOnly[0]<.1f,"explicit bent-normal diagnostic was disabled at zero AO");
        }
        std::printf("AO matrix %u; actual RGB diffuse AO [%.6f, %.6f, %.6f]; raw roughness .12, texture/baked/geometry %.6f/%.6f/%.6f\n",
            matrix,exposedAo[0],exposedAo[1],exposedAo[2],effectiveTexture,effectiveBaked,effectiveGeo);
        std::puts("NativePBR 0.51 material AO/roughness regression passed");
    }
}
int wmain(int argc,wchar_t** argv)
{
    if(argc<4 || argc>5){
        std::fputs("Usage: MaterialAo51Probe MaterialProbeVS.hlsl BASELINE.cso CANDIDATE.cso [basic]\n",stderr);
        return 1;
    }
    try { MeasureAo51(argv[1],argv[2],argv[3],argc==5 && std::wstring_view(argv[4])==L"basic"); return 0; }
    catch(const std::exception& ex){std::fprintf(stderr,"FAIL: %s\n",ex.what());return 2;}
}
