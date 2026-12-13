#include "../src/LightingSettings.cpp"
#include <cassert>

int main()
{
    using namespace NativePbr;
    assert(!std::filesystem::exists(iniPath)); // Run in a fresh scratch directory only.
    std::filesystem::create_directories(std::filesystem::path(iniPath).parent_path());
    auto put = [](std::string_view bytes) {
        std::ofstream output(iniPath, std::ios::binary | std::ios::trunc);
        output << bytes;
        output.close();
        assert(output);
    };
    const std::string fixture =
        "\xef\xbb\xbf; original comment = preserved\r\n"
        "[Day] ; section comment\r\nExposure=0\r\n"
        "[SkyVolume.13] ; don't renumber\r\nCellFormID=0xFE123456; hexadecimal\r\n"
        "ReflectionMap=\"textures\\rooms\\room ; rare.dds\" ; keep\r\nMaxX=120 ; dimension\r\n"
        "[Material.00042]\r\nMask = textures\\a;b_mro.dds ; path comment\r\n"
        "FuzzWeight=.2; earlier duplicate\r\nFuzzWeight=.5 ; final value\r\n"
        "UnknownMaterialKey=don't touch\r\n"
        "[Day]\r\nExposure  = 0.25  ; final override\r\n"
        "[Probe]\r\nEnabled = 1; switch\r\n"
        "[Unrecognized.Section]\r\nFutureVersionKey=opaque;raw\r\n# retained trailing line";
    put(fixture);
    const auto parsed = ReadSettings();
    assert(parsed && parsed->scene[0][0] == .25f && parsed->dynamicProbe);
    assert(parsed->skyVolumes.size() == 1 && parsed->skyVolumes[0].cell == 0xFE123456u);
    assert(parsed->skyVolumes[0].bounds[3] == 120.f);
    assert(parsed->skyVolumes[0].reflectionMap == R"(textures\rooms\room ; rare.dds)");
    assert(parsed->materials.size() == 1 && parsed->materials[0].values[3] == .5f);
    assert(std::string_view(parsed->materials[0].mask.data()) == R"(textures\a;b_mro.dds)");
    savedSettings = *parsed;
    auto edited = *parsed;
    edited.scene[0][0] = .75f;
    assert(SaveSettings(edited) == IniSave::ok);
    auto expected = fixture;
    expected.replace(expected.find("0.25"), 4, "0.75");
    assert(IniFileBytes() == expected);
    savedSettings = edited;
    assert(SaveSettings(edited) == IniSave::ok && IniFileBytes() == expected);

    // Missing scalar is inserted at the last matching section; other text/rows persist.
    edited.scene[0][1] = 2.f;
    assert(SaveSettings(edited) == IniSave::ok);
    auto saved = ReadSettings();
    assert(saved && saved->scene[0][1] == 2.f);
    auto bytes = IniFileBytes();
    assert(bytes && bytes->find("Environment=2\r\n[Probe]") != bytes->npos);
    assert(bytes->find("[Material.00042]") != bytes->npos && bytes->ends_with("# retained trailing line"));
    savedSettings = edited;

    // Reset to inheritance must remove the effect of ALL duplicate definitions.
    edited.materials[0].specified.reset(3);
    assert(SaveSettings(edited) == IniSave::ok);
    saved = ReadSettings();
    assert(saved && !saved->materials[0].specified.test(3));
    bytes = IniFileBytes();
    assert(bytes && bytes->find("FuzzWeight=; earlier duplicate") != bytes->npos);
    assert(bytes->find("FuzzWeight= ; final value") != bytes->npos);
    savedSettings = edited;

    // Menu-created material appends without replacing existing content.
    edited.materials.emplace_back();
    const auto addedMask = R"(textures\new ; path_mro.dds)";
    std::copy_n(addedMask, std::strlen(addedMask), edited.materials.back().mask.begin());
    assert(SaveSettings(edited) == IniSave::ok);
    bytes = IniFileBytes();
    assert(bytes && bytes->find("[Material.00042]") != bytes->npos && bytes->find("[Material.2]") != bytes->npos);
    saved = ReadSettings();
    assert(saved && saved->materials.size() == 2 && std::string_view(saved->materials[1].mask.data()) == addedMask);
    savedSettings = edited;

    const auto original = *bytes;
    edited.materials.erase(edited.materials.begin());
    assert(SaveSettings(edited) == IniSave::structuralEdit);
    assert(IniFileBytes() == original);

    // Locked sharing permits read but not replacement; original remains valid.
    const auto handle = CreateFileA(iniPath, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(handle != INVALID_HANDLE_VALUE);
    edited = savedSettings;
    edited.scene[0][0] = -.5f;
    assert(SaveSettings(edited) == IniSave::ioError);
    assert(CloseHandle(handle));
    assert(IniFileBytes() == original);
    for (const auto& file : std::filesystem::directory_iterator(std::filesystem::path(iniPath).parent_path()))
        assert(file.path().filename() == "NativePBR.ini");

    // A newer known change on disk requires reloading, even if a different slider changed.
    put(original + "[Probe]\r\nEnabled=0\r\n");
    assert(SaveSettings(edited) == IniSave::changedOnDisk);
    assert(IniFileBytes() == original + "[Probe]\r\nEnabled=0\r\n");

    assert(std::filesystem::remove(iniPath));
    assert(SaveSettings(edited) == IniSave::ok);
    saved = ReadSettings();
    assert(saved && saved->scene[0][0] == -.5f && saved->materials.size() == 2);
    assert(std::filesystem::remove(iniPath));
    put("[Material.42]\nMask=textures/ev-test_mro.dds\nIndirectDiffuseEV=1.25\nIndirectSpecularEV=-8 ; clamped\n");
    const auto lightingIni = ReadSettings();
    assert(lightingIni && lightingIni->materials.size() == 1);
    const auto vals = ResolveMaterialLighting(*lightingIni, false, neutral, "textures/ev-test_mro.dds", nullptr, {});
    assert(vals[100] == 1.25f && vals[101] == -4.f);
    const auto skipped = ResolveMaterialLighting(*lightingIni, true, neutral, "textures/ev-test_mro.dds", nullptr, {});
    assert(skipped[100] == 0.f && skipped[101] == 0.f);
    savedSettings = *lightingIni;
    auto changed = *lightingIni;
    changed.materials[0].values[44] = -0.75f;
    assert(SaveSettings(changed) == IniSave::ok);
    auto post = IniFileBytes();
    assert(post && post->find("IndirectSpecularEV=-0.75 ; clamped") != post->npos);
    std::puts("PASS: per-material indirect EV parsing, limits, preview bypass, and comment-preserving save.");
    std::puts("PASS: comments, CRLF/BOM, keys, repeats, numbered sections, new values, material inheritance and append, structure guard, lock/atomic replace, concurrent edit, first creation.");
}
