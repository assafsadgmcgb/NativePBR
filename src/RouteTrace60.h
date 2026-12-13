#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
namespace NativePbr::Trace60 {
template<class Key, std::size_t Count>
class Throttle {
    static_assert(Count > 0);
    struct Sample { Key key{}; std::uint64_t at{}; bool used{}; };
    std::array<Sample,Count> samples{};
    std::size_t next{};
public:
    bool Allow(const Key& key, std::uint64_t now, std::uint64_t interval) {
        for(auto& s:samples) {
            if(!s.used || s.key!=key) continue;
            if(now>=s.at && now-s.at<interval) return false;
            s.at=now;
            return true;
        }
        samples[next]={key,now,true};
        next=(next+1)%Count;
        return true;
    }
};
struct ShaderDecision {
    std::size_t mask{};
    std::uintptr_t shader{};
    bool replacement{};
    bool operator==(const ShaderDecision&) const=default;
};
}
