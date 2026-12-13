#include "../src/MaterialRoute57.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
using namespace NativePbr::MaterialRoute57;
using Blob=std::vector<unsigned char>;
Blob read(const char* p) { std::ifstream s(p,std::ios::binary); return {std::istreambuf_iterator<char>(s),{}}; }
int main(int c,char** v) {
    if(c!=5) return 2;
    const auto lamp=read(v[1]);
    assert(lamp.size()==lampByteCount && !std::memcmp(lamp.data()+4,lampId.data(),16));
    for(int i=2;i<c;++i) {
        auto replacement=read(v[i]);
        assert(SameIo(lamp,replacement));
        auto bad=replacement; bad.resize(31);
        assert(!SameIo(lamp,bad));
        auto signature=Chunk(replacement,"ISGN");
        assert(!signature.empty());
        auto off=static_cast<std::size_t>(signature.data()-replacement.data());
        bad=replacement; bad[off+8+24+16]=13; // perturb a register
        assert(!SameIo(lamp,bad));
        bad=replacement; bad[off+8+21]=15; // request additional SV_POSITION lanes
        assert(!SameIo(lamp,bad));
        signature=Chunk(replacement,"OSGN"); off=static_cast<std::size_t>(signature.data()-replacement.data());
        bad=replacement; bad[off+8+24+20]=7;
        assert(!SameIo(lamp,bad));
    }
    assert(Approve({true,true,true,true,true,true}));
    assert(!Approve({false,true,true,true,true,true}));
    assert(!Approve({true,false,true,true,true,true}));
    assert(!Approve({true,true,false,true,true,true}));
    assert(!Approve({true,true,true,false,true,true}));
    assert(!Approve({true,true,true,true,false,true}));
    assert(!Approve({true,true,true,true,true,false}));
    assert(DrawAllowed(true,true,true,onlyTechnique));
    assert(!DrawAllowed(false,true,true,onlyTechnique));
    assert(!DrawAllowed(true,false,true,onlyTechnique));
    assert(!DrawAllowed(true,true,false,onlyTechnique));
    assert(!DrawAllowed(true,true,true,onlyTechnique+1));
    std::cout<<"PASS: 3 captured shader IO matches and 12 altered ABI cases; named/ENB/version/provenance/technique/linkage gates\n";
}
