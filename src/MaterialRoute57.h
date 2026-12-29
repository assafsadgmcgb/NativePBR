#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace NativePbr::MaterialRoute57 {
using Bytes = std::span<const unsigned char>;
inline constexpr std::array<unsigned char, 16> lampId{0xcb,0xad,0xb3,0xc9,0xda,0x01,0x64,0x35,0x60,0xf0,0x59,0x48,0xe4,0x3d,0x9a,0xd1};
inline constexpr std::array<unsigned char, 16> originalId{0x40,0xfc,0xdd,0xd5,0xa4,0xb6,0x81,0x16,0xdb,0xa6,0x78,0xfd,0x3e,0x22,0xd9,0x7c};
inline constexpr std::uint32_t onlyTechnique=0x01400201;
inline constexpr std::size_t lampByteCount=49724;
struct Gate {
    bool optIn{}, enbDeferred{}, exactLampVersion{}, directLampCaller{}, noClassLinkage{}, signatures{};
};
constexpr bool Approve(Gate g) {
    return g.optIn && g.enbDeferred && g.exactLampVersion && g.directLampCaller && g.noClassLinkage && g.signatures;
}
constexpr bool DrawAllowed(bool named, bool recordMatches, bool stampedShader, std::uint32_t technique) {
    return named && recordMatches && stampedShader && technique == onlyTechnique;
}
inline std::uint32_t U32(Bytes b,std::size_t p) {
    std::uint32_t out{};
    if (p <= b.size() && b.size()-p>=4) std::memcpy(&out,b.data()+p,4);
    return out;
}
inline Bytes Chunk(Bytes b,std::string_view four) {
    if (b.size()<32 || four.size()!=4 || std::memcmp(b.data(),"DXBC",4)!=0 || U32(b,24)!=b.size()) return {};
    const auto count=U32(b,28);
    if (!count || count>64 || count>(b.size()-32)/4) return {};
    Bytes found{};
    for (std::size_t i=0;i<count;++i) {
        const auto p=U32(b,32+i*4);
        if (p<32+count*4 || p>b.size() || b.size()-p<8) return {};
        const auto length=U32(b,p+4);
        if (length>b.size()-p-8) return {};
        if (std::memcmp(b.data()+p,four.data(),4)==0) {
            if (!found.empty() || length<8) return {};
            found=b.subspan(p+8,length);
        }
    }
    return found;
}
inline std::string_view Name(Bytes b,std::uint32_t p,std::size_t firstName) {
    if (p<firstName || p>=b.size()) return {};
    const char* s=reinterpret_cast<const char*>(b.data()+p);
    const void* end=std::memchr(s,0,b.size()-p);
    if (!end) return {};
    return {s,static_cast<std::size_t>(static_cast<const char*>(end)-s)};
}
inline bool SameSemantic(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; };
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) if (lower(a[i]) != lower(b[i])) return false;
    return true;
}
inline bool SameSignature(Bytes provider, Bytes replacement, bool input, bool lamplighter = true, bool fixedCount = true) {
    const auto name=input?"ISGN":"OSGN";
    const auto a=Chunk(provider,name), b=Chunk(replacement,name);
    const auto count=U32(a,0);
    if (!count || count>32 || (lamplighter && fixedCount && count!=(input?14u:3u)) || count!=U32(b,0) || U32(a,4)!=8 || U32(b,4)!=8) return false;
    const std::size_t rowsEnd=8+count*24;
    if (a.size()<rowsEnd || b.size()<rowsEnd) return false;
    for (std::size_t p=8;p<rowsEnd;p+=24) {
        const auto sa=Name(a,U32(a,p),rowsEnd), sb=Name(b,U32(b,p),rowsEnd);
        if (sa.empty() || !SameSemantic(sa, sb)) return false;
        // Semantic index, system value, component type and register must match.
        if (std::memcmp(a.data()+p+4,b.data()+p+4,16)!=0 || a[p+20]!=b[p+20]) return false;
        // Replacement input may consume fewer lanes (e.g. unused SV_POSITION) but never more.
        if (input ? (lamplighter && (b[p+21] & ~a[p+21])!=0) : (b[p+21]!=a[p+21])) return false;
    }
    return true;
}
inline bool MatchingIo(Bytes a,Bytes b) { return SameSignature(a,b,true,false) && SameSignature(a,b,false,false); }
inline bool SameIo(Bytes a,Bytes b) { return SameSignature(a,b,true) && SameSignature(a,b,false); }
}
