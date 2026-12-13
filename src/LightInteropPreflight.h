#pragma once
#include <cstdint>
namespace NativePbr::LightingInterop {
struct Version { unsigned major{}, minor{}, patch{}, build{}; bool known{}; };
constexpr Version Decode(std::uint32_t revision, std::uint32_t packed) {
    if (revision != 1 || !packed) return {};
    return {packed >> 24, (packed >> 16) & 255u, (packed >> 4) & 4095u, packed & 15u, true};
}
enum class State { absent, providerUnverified, terrainHelperConflict, communityShadersConflict };
constexpr State Classify(bool lamp, Version v, bool terrainHelper, bool cs) {
    if (!lamp) return State::absent;
    if (cs) return State::communityShadersConflict;
    if (terrainHelper && v.known && v.major == 1 && v.minor == 3 && v.patch <= 1)
        return State::terrainHelperConflict;
    return State::providerUnverified;
}
}
