#include "../src/NifMaterialReload.h"
#include <filesystem>
#include <iostream>

int wmain(int argc, wchar_t** argv)
{
    if (argc != 4) return 2;
    const auto hair = NativePbr::InspectNifMaterials(argv[1]);
    const auto armor = NativePbr::InspectNifMaterials(argv[2]);
    if (!hair || !armor || hair->empty() || armor->empty()) {
        std::cerr << "Unable to read both Skyrim SE BS100 material fixtures.\n";
        return 3;
    }
    unsigned hairCount = 0;
    unsigned protectedCount = 0;
    const std::wstring output = argv[3];
    if (std::filesystem::exists(output)) return 4;
    for (const auto& entry : *hair) {
        if (!entry.material.hairTint) continue;
        ++hairCount;
        if (entry.material.environmentMap) return 5;
        if (!NativePbr::PatchNifMasks(argv[1], output, {{entry.blockIndex, "textures\\validation_mro.dds"}}) &&
            !std::filesystem::exists(output)) ++protectedCount;
    }
    unsigned armorHairCount = 0;
    unsigned armorEnvironmentCount = 0;
    for (const auto& entry : *armor) {
        if (entry.material.hairTint) ++armorHairCount;
        if (entry.material.environmentMap) ++armorEnvironmentCount;
    }
    std::cout << "Hair shape count: " << hair->size() << "; HairTint: " << hairCount
              << "; verified rejection of PBR mask patch: " << protectedCount << '\n';
    std::cout << "Control shape count: " << armor->size() << "; HairTint: " << armorHairCount
              << "; Environment Map: " << armorEnvironmentCount << '\n';
    return hairCount > 0 && protectedCount == hairCount && armorHairCount == 0 ? 0 : 6;
}