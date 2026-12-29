#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
namespace NativePbr {
struct ScreenContract80 { std::uint32_t technique; std::array<unsigned char,16> shader; std::size_t size; };
inline constexpr ScreenContract80 screenContracts80[] = {
#include "LampScreen80.inl"
};
static_assert(sizeof(screenContracts80)/sizeof(screenContracts80[0])==65);
inline constexpr unsigned screenFlag80=0x80000000u;
inline constexpr bool IsScreenTechnique90(unsigned tech) {
    for (auto& row:screenContracts80) if (tech==row.technique) return true;
    return false;
}
// An exact cache hit is restricted to one technique. For regenerated shaders
// constrain the signature mask to the 65 known techniques at creation AND draw.
inline constexpr bool MatchesLamp90(unsigned tag,unsigned tech) {
    const auto fixed=tag & ~screenFlag80;
    return (!fixed || fixed==tech) && (!(tag&screenFlag80) || IsScreenTechnique90(tech));
}
}
