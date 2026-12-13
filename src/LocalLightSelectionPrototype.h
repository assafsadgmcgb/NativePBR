#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace NativePbr::LightBridgePrototype {
enum class Visibility : std::uint8_t { unknown, unshadowed, visible, occluded };
struct Vec3 { float x{}, y{}, z{}; bool operator==(const Vec3&) const = default; };
struct PointLight {
    std::uint64_t stableId{}, partition{};
    Vec3 position{}, radiance{};
    float radius{};
    Visibility visibility{};
    bool operator==(const PointLight&) const = default;
};
struct Draw {
    std::uint64_t frame{}, partition{};
    Vec3 center{};
    float boundsRadius{};
    // Include *all* lights contributing to this draw, from both Skyrim and ENB.
    bool baselineComplete{};
    std::span<const std::uint64_t> baseline;
};
struct PartitionSnapshot {
    std::uint64_t frame{}, partition{};
    bool complete{}; // producer confirms spatial coverage and immutable frame snapshot
    std::span<const PointLight> lights;
};
struct Ranked { PointLight light{}; double score{}; };
struct Selection { std::array<Ranked, 4> lights{}; std::size_t count{}; };
inline bool Finite(Vec3 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
inline Selection Select(const Draw& draw, const PartitionSnapshot& packet) {
    constexpr std::size_t maxProviderLights = 64;
    if (!draw.frame || !draw.partition || !draw.baselineComplete || !packet.complete ||
        draw.frame != packet.frame || draw.partition != packet.partition || !Finite(draw.center) ||
        !std::isfinite(draw.boundsRadius) || draw.boundsRadius < 0 || draw.baseline.size() > 64 ||
        packet.lights.size() > maxProviderLights || std::ranges::find(draw.baseline, 0ull) != draw.baseline.end())
        return {};
    Selection result;
    for (std::size_t i = 0; i < packet.lights.size(); ++i) {
        const auto& p = packet.lights[i];
        if (!p.stableId || p.partition != draw.partition || !Finite(p.position) || !Finite(p.radiance) ||
            !std::isfinite(p.radius) || p.radius <= 0 || p.radiance.x < 0 || p.radiance.y < 0 || p.radiance.z < 0)
            return {};
        bool same = false;
        for (std::size_t j = 0; j < i; ++j) {
            const auto& previous = packet.lights[j];
            if (previous.stableId != p.stableId) continue;
            if (!(previous == p)) return {}; // producer conflict: never guess
            same = true;
            break;
        }
        if (same || (p.visibility != Visibility::visible && p.visibility != Visibility::unshadowed) ||
            std::ranges::find(draw.baseline, p.stableId) != draw.baseline.end())
            continue;
        const auto d = std::hypot(double(p.position.x) - draw.center.x, double(p.position.y) - draw.center.y,
                                 double(p.position.z) - draw.center.z);
        const auto distance = std::max(0.0, d - draw.boundsRadius);
        if (distance >= p.radius) continue;
        const auto normalized = distance / p.radius;
        const auto score = (1.0 - normalized * normalized) * std::max({p.radiance.x, p.radiance.y, p.radiance.z});
        if (score <= 0.0) continue;
        const auto better = [score, id = p.stableId](const Ranked& other) {
            return score > other.score || (score == other.score && id < other.light.stableId);
        };
        std::size_t index = 0;
        while (index < result.count && !better(result.lights[index])) ++index;
        if (index == result.lights.size()) continue;
        const auto newCount = std::min(result.count + 1, result.lights.size());
        for (auto slot = newCount - 1; slot > index; --slot) result.lights[slot] = result.lights[slot - 1];
        result.lights[index] = {p, score};
        result.count = newCount;
    }
    return result;
}
}
