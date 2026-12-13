#include "../src/LightingSettings.cpp"
#include <cassert>
#include <cstring>
int main()
{
    using namespace NativePbr;
    std::ofstream file(iniPath);
    file << "[Surface]\nPreserveHighlightHue=1\nColoredMetalDirectCalibration=1\nContinuousPointEmitter=1\n"
            "[SkyVolume]\nCellFormID=0xFE123456\nMaxX=100\nMaxY=100\nMaxZ=100\nReflectionMap=textures\\PBR\\RoomA.dds\n"
            "[SkyVolume.2]\nCellFormID=0xFE123456\nMinX=60\nMaxX=150\nMaxY=100\nMaxZ=100\nReflectionMap=textures\\PBR\\RoomB.dds\n"
            "[SkyVolume.3]\nCellFormID=0xFE123457\nMinX=-50\nMaxX=120\nMaxY=100\nMaxZ=100\n";
    file.close();
    const auto first = ReadSettings();
    assert(first && first->skyVolumes.size() == 3);
    assert(first->surface[12] == 1.f && first->surface[13] == 1.f && first->surface[14] == 1.f);
    auto edited = *first;
    edited.surface[12] = 0.65f;
    const auto untouched = edited.surface;
    ui.checkbox = [](const char*, bool*) { return false; };
    DrawLightingSwitches(edited, false);
    assert(edited.surface == untouched);
    ui.checkbox = [](const char* label, bool* value) {
        if (label != surfaceControls[13].label) return false;
        *value = false;
        return true;
    };
    DrawLightingSwitches(edited, false);
    auto expected = untouched;
    expected[13] = 0.f;
    assert(edited.surface == expected);
    RegisterLightingMenu([](const char* message) { assert(std::strstr(message, "INI tuning stays active")); });
    assert(!registered);
    std::puts("PASS: menu preview preserves fractional INI values, checkbox edits one setting, framework absent retains INI.");
    auto values = neutral;
    std::array<std::string_view, 4> maps{};
    SetSkyVolume(*first, Scene{12.f, SceneKind::interior, 0xFE123456u}, values, maps);
    assert(maps[0] == R"(textures\PBR\RoomA.dds)" && maps[1] == R"(textures\PBR\RoomB.dds)" && maps[2].empty());
    assert(values[67] == 1.f && values[75] == 1.f && values[72] == 60.f && values[83] == 0.f);
    values = neutral;
    maps = {};
    SetSkyVolume(*first, Scene{12.f, SceneKind::interior, 0xFE123457u}, values, maps);
    assert(values[67] == 1.f && values[64] == -50.f && values[75] == 0.f && maps[0].empty());
    values = neutral;
    maps = {};
    SetSkyVolume(*first, Scene{12.f, SceneKind::exterior, 0xFE123456u}, values, maps);
    assert(values == neutral && maps[0].empty());
    savedSettings = *first; assert(SaveSettings(*first) == IniSave::ok);
    const auto saved = ReadSettings();
    assert(saved && saved->skyVolumes == first->skyVolumes && saved->surface == first->surface);
    MaterialDiagnosticSample sample;
    assert(!DiagnosticIsFresh(sample, 500));
    sample.state = "bound";
    sample.lastUpdate = 500;
    assert(DiagnosticIsFresh(sample, 1250) && !DiagnosticIsFresh(sample, 1251));
    assert(!DiagnosticIsFresh(sample, 499));
    sample = {};
    assert(!DiagnosticIsFresh(sample, 500));
    std::puts("PASS: an empty or expired room diagnostic is not displayed.");
    std::puts("Room cubemap path and lighting switches: INI round-trip, legacy section, cell filter and exterior fallback passed.");
}