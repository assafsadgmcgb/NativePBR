#pragma once
#include <string_view>
namespace NativePbr {
    // Classification only. Always open/cache the unmodified texture path.
    constexpr std::string_view PackedStem(std::string_view name)
    {
        if (name.size() >= 4) {
            auto ext = name.substr(name.size()-4);
            if (ext[0]=='.' && (ext[1]=='D'||ext[1]=='d') && (ext[2]=='D'||ext[2]=='d') &&
                (ext[3]=='S'||ext[3]=='s')) name.remove_suffix(4);
        }
        if (name.ends_with('_')) name.remove_suffix(1);
        return name;
    }
}
