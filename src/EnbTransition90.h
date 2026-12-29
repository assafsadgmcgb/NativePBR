#pragma once
#include <cstdint>
namespace NativePbr {
struct EnbTransition90 {
    std::uint64_t last{}, changed{};
    unsigned scene{};
    bool initialized{};
    // Quantize the fade into 7 bits. The whole feature word stays exact in float.
    unsigned Reject(std::uint64_t now, unsigned current, bool reset) {
        if (!initialized || scene!=current || now<last || now-last>500 || reset) {
            changed=now; scene=current; initialized=true;
        }
        last=now;
        auto dt=now-changed;
        if (dt<65) return 127;
        if (dt>=385) return 0;
        return static_cast<unsigned>((385-dt)*127/320);
    }
};
}
