#include "../src/LocalLightSelectionPrototype.h"
#include <array>
#include <cassert>
#include <iostream>
#include <limits>
using namespace NativePbr::LightBridgePrototype;

int main() {
    const auto lamp = [](std::uint64_t id, float x, float intensity, Visibility v = Visibility::unshadowed) {
        return PointLight{id, 8, {x,0,0}, {intensity,0,0}, 10, v};
    };
    const std::array<std::uint64_t, 2> already{91,99}; // vanilla + ENB
    const Draw draw{12,8,{0,0,0},1,true,already};
    constexpr std::array<std::uint64_t,4> expected{1,2,4,8};
    auto lights = std::array{
        lamp(91,0,100), lamp(99,0,100), lamp(10,0,100,Visibility::unknown),
        lamp(11,0,100,Visibility::occluded), lamp(12,11,100), lamp(1,0,5),
        lamp(8,0,2,Visibility::visible), lamp(4,0,3), lamp(2,0,3), lamp(3,0,1), lamp(4,0,3)};
    auto snapshot = PartitionSnapshot{12,8,true,lights};
    auto checkOrder = [&](const Selection& result) {
        assert(result.count == expected.size());
        for (std::size_t i=0; i<expected.size(); ++i) assert(result.lights[i].light.stableId == expected[i]);
    };
    checkOrder(Select(draw,snapshot));
    std::ranges::reverse(lights);
    checkOrder(Select(draw,snapshot));
    auto wrong = snapshot;
    wrong.frame = 11;
    assert(!Select(draw,wrong).count);
    wrong = snapshot;
    wrong.partition = 7;
    assert(!Select(draw,wrong).count);
    wrong = snapshot;
    wrong.complete = false;
    assert(!Select(draw,wrong).count);
    auto unreadableBaseline = draw;
    unreadableBaseline.baselineComplete = false;
    assert(!Select(unreadableBaseline,snapshot).count);
    const std::array<std::uint64_t,1> badId{0};
    unreadableBaseline = draw;
    unreadableBaseline.baseline = badId;
    assert(!Select(unreadableBaseline,snapshot).count);
    const std::array<PointLight,65> oversized{};
    wrong = snapshot;
    wrong.lights = oversized;
    assert(!Select(draw,wrong).count);
    lights.front().radiance.x = 7; // same id, conflicting provider data
    assert(!Select(draw,snapshot).count);
    lights.front().radiance.x = std::numeric_limits<float>::quiet_NaN();
    assert(!Select(draw,snapshot).count);
    const std::array edge{lamp(14,10.5f,10),lamp(15,11,10)};
    assert(Select(draw,{12,8,true,edge}).count==1);
    std::cout << "PASS: same-frame/same-partition gates, stable-ID deduplication (including engine and ENB), "
                 "visibility, volume overlap, deterministic top four, oversized/missing/invalid input fallback\n";
}
