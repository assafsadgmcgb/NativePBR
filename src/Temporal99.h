#pragma once
#include <cstdint>
namespace NativePbr {
struct TemporalInput99 {
    unsigned frame, stageFrame, generation;
    std::uintptr_t identity;
    bool written, enabled;
};
enum class Age99 : unsigned { Missing, Unknown, Current, Previous, Stale, Recreated, Cut };
struct FieldAge99 {
    std::uintptr_t identity{};
    unsigned generation{}, blockedFrame{};
    Age99 blocked=Age99::Missing;
    Age99 Evaluate(TemporalInput99 v) {
        const auto previous = identity;
        const bool cut = generation != v.generation;
        generation = v.generation;
        identity = v.enabled ? v.identity : 0;
        if (!identity) return Age99::Missing;
        if (cut || previous != identity) {
            blockedFrame=v.frame;
            blocked=cut ? Age99::Cut : Age99::Recreated;
        }
        // Every draw of a newly-created texture in this frame is untrusted.
        if (blocked!=Age99::Missing && blockedFrame==v.frame) return blocked;
        blocked=Age99::Missing;
        if (!v.written) return Age99::Unknown;
        switch (v.frame-v.stageFrame) {
        case 0: return Age99::Current;
        case 1: return Age99::Previous;
        default: return Age99::Stale;
        }
    }
};
}
