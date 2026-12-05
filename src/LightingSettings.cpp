#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "LightingSettings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace NativePbr
{
    namespace
    {
        constexpr std::uintptr_t calendarRva = 0x1ec0a80; // SE 1.5.97, Address Library 514287
        constexpr std::uintptr_t playerRva = 0x2f26ef8; // SE 1.5.97, Address Library 517014
        constexpr std::uintptr_t skyGetterRva = 0x177790; // SE 1.5.97, Address Library 13789
        constexpr char iniPath[] = "Data/SKSE/Plugins/NativePBR.ini";
        constexpr char tempPath[] = "Data/SKSE/Plugins/NativePBR.ini.tmp";

        struct Control
        {
            const char* key;
            const char* label;
            float initial;
            float minimum;
            float maximum;
            const char* help = nullptr;
        };

        constexpr std::array sceneControls{
            Control{"Exposure", "亮度补偿 (EV)", 0.f, -2.f, 2.f, "按 EV 调整材质输出，+1 为两倍。ENB 后期仍可做场景曝光。"},
            Control{"Environment", "环境反射", 1.f, 0.f, 3.f, "静态和动态环境镜面反射倍率。"},
            Control{"ReflectionFill", "低频反光补偿", 0.f, 0.f, 1.f, "混入低频环境反光，适合旧立方贴图在阴影中偏暗的材质。"},
            Control{"ProbeDiffuse", "动态探针漫反射", 0.f, 0.f, 1.f, "将探针估计的低频环境光混入漫反射，需启用动态探针。"},
        };
        constexpr std::array surfaceControls{
            Control{"PointBounce", "局部点光间接反光", 1.f, 0.f, 3.f, "调节旧环境贴图路径的局部点光间接反光近似。"},
            Control{"Roughness", "粗糙度偏移", 0.f, -0.35f, 0.35f, "加到贴图粗糙度的偏移量，负值令高光更窄。"},
            Control{"DirectSpecular", "直射高光", 1.f, 0.f, 3.f, "直射高光倍率。"},
            Control{"DiffuseAO", "漫反射遮蔽", 1.f, 0.f, 2.f, "漫反射受 MRO 或 ORM 遮蔽的程度。"},
            Control{"SpecularAO", "镜面遮蔽", 1.f, 0.f, 2.f, "镜面反射受 MRO 或 ORM 遮蔽的程度。"},
            Control{"MicroShadows", "直射光微阴影", 0.f, 0.f, 1.f, "用材质 AO 近似直射光下凹处的微阴影。"},
            Control{"VertexAO", "顶点遮蔽强度", 1.f, 0.f, 1.f, "烘焙在顶点色中的遮蔽强度，0 移除暗部并保留色相。"},
            Control{"IndirectShadow", "间接光阴影", 0.f, 0.f, 1.f, "使用方向光阴影适度压低环境光和反射。"},
        };
        constexpr std::array probeControls{
            Control{"SpecularWeight", "动态镜面混合强度", 1.f, 0.f, 1.f, "已采集方向与静态环境贴图混合，0 使用静态路径。"},
            Control{"RadianceEV", "探针辐射亮度 (EV)", 0.f, -2.f, 2.f, "同时标定探针镜面与漫反射辐射，+1 为两倍。与 ENB 曝光独立。"},
            Control{"TransitionSeconds", "反射过渡时间（秒）", 0.45f, 0.f, 1.f, "启用、关闭以及重建探针时，逐渐切换动态与静态反射。0 使用即时切换。"},
        };
        constexpr std::array wetnessControls{
            Control{"Weight", "装备湿润", 0.f, 0.f, 1.f, "雨中逐渐变湿，停雨后逐渐恢复。为 0 时关闭天气湿润。"},
            Control{"RainFlow", "雨水流动", 0.f, 0.f, 1.f, "斜面沿重力方向的流水强度。"},
            Control{"RainDrops", "雨滴波纹", 0.f, 0.f, 1.f, "朝上表面的雨滴法线强度。"},
            Control{"Puddles", "局部积水", 0.f, 0.f, 1.f, "在平缓且朝上的湿润表面形成水膜。"},
            Control{"Shelter", "阴影遮雨", 0.f, 0.f, 1.f, "通过方向光阴影近似屋檐或树荫的遮雨。"},
        };
        constexpr std::array<const char*, 3> sceneKeys{"Day", "Night", "Interior"};
        constexpr std::array<const char*, 3> sceneTitles{"户外白天", "户外夜晚", "室内"};

        struct MaterialSettings
        {
            std::array<float, 21> values{0.f, 1.f, 0.f, 0.f, 0.45f, 0.f, 0.04f, 0.f, 0.2f,
                192.f, 0.1f, 0.25f, 1.f, 1.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f, 0.04f};
            std::array<char, 256> mask{}, fuzzMap{}, coatColorMap{}, coatNormalMap{};
            bool operator==(const MaterialSettings&) const = default;
        };

        struct Settings
        {
            std::array<std::array<float, 4>, 3> scene{{{0.f, 1.f, 0.f, 0.f}, {0.f, 1.f, 0.f, 0.f}, {0.f, 1.f, 0.f, 0.f}}};
            std::array<float, 8> surface{1.f, 0.f, 1.f, 1.f, 1.f, 0.f, 1.f, 0.f};
            std::array<float, 3> probe{1.f, 0.f, 0.45f};
            std::array<float, 5> wetness{};
            std::vector<MaterialSettings> materials;
            bool dynamicProbe = false;
            bool operator==(const Settings&) const = default;
        };

        constexpr LightingValues neutral{0.f, 1.f, 0.f, 1.f, 0.f, 1.f, 1.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.04f, 0.f, 0.f};
        constexpr std::array materialControls{
            sceneControls[0], sceneControls[1], surfaceControls[1],
            Control{"FuzzWeight", "绒毛覆盖", 0.f, 0.f, 1.f, "绒毛覆盖与反射权重，有贴图时再乘其 Alpha。"},
            Control{"FuzzRoughness", "绒毛粗糙度", 0.45f, 0.15f, 1.f, "控制绒毛高光宽度。"},
            Control{"GlintWeight", "微闪高光", 0.f, 0.f, 1.f, "调节近距离局部颗粒高光，缩小时自动淡出。"},
            Control{"SpecularLevel", "非金属反射率 (F0)", 0.04f, 0.f, 0.16f, "正视时非金属基底的镜面反射率，默认 0.04。"},
            Control{"CoatWeight", "清漆覆盖", 0.f, 0.f, 1.f, "清漆层覆盖比例，有覆盖贴图时再乘其 Alpha。"},
            Control{"CoatRoughness", "清漆粗糙度", 0.2f, 0.045f, 1.f, "控制涂层高光的宽度和环境反射清晰度。"},
            Control{"GlintScale", "微闪颗粒密度", 192.f, 16.f, 768.f, "每个 UV 单位划分的网格数，越大颗粒越细。"},
            Control{"GlintCoverage", "微闪覆盖比例", 0.1f, 0.02f, 1.f, "能产生微闪的网格比例，达到 1 时颗粒间的亮度差消失。"},
            Control{"GlintRoughness", "微闪粗糙度", 0.25f, 0.05f, 1.f, "越低越集中于镜面方向。"},
            Control{"FuzzRed", "绒毛红色倍率", 1.f, 0.f, 1.f, "绒毛线性红色倍率。"},
            Control{"FuzzGreen", "绒毛绿色倍率", 1.f, 0.f, 1.f, "绒毛线性绿色倍率。"},
            Control{"FuzzBlue", "绒毛蓝色倍率", 1.f, 0.f, 1.f, "绒毛线性蓝色倍率。"},
            Control{"ThinTransmission", "薄片背光透射", 0.f, 0.f, 1.f, "让非金属薄布在背光时透出底色。"},
            Control{"Subsurface", "次表面散射", 0.f, 0.f, 1.f, "柔化玉石、蜡等非金属表面的明暗交界。"},
            Control{"CoatRed", "清漆红色透射", 1.f, 0.f, 1.f, "清漆下方材质的线性红色滤光倍率。1 不染色。"},
            Control{"CoatGreen", "清漆绿色透射", 1.f, 0.f, 1.f, "清漆下方材质的线性绿色滤光倍率。1 不染色。"},
            Control{"CoatBlue", "清漆蓝色透射", 1.f, 0.f, 1.f, "清漆下方材质的线性蓝色滤光倍率。1 不染色。"},
            Control{"CoatF0", "清漆镜面反射率 (F0)", 0.04f, 0.f, 0.16f, "涂层正视反射率。0.04 约合折射率 1.5。"},
        };
        std::mutex settingsMutex;
        Settings settings;
        Settings savedSettings;
        std::atomic_uint64_t settingsRevision{1};
        std::atomic_bool bypass{false};
        std::atomic_bool probeRequested{false};
        std::atomic_uint probeTransitionMs{450};
        bool registered = false;
        const char* saveStatus = "";
        void (*writeLog)(const char*) = nullptr;

        template<class T>
        T Field(const void* pointer, std::size_t offset)
        {
            return *reinterpret_cast<const T*>(static_cast<const char*>(pointer) + offset);
        }

        std::string_view Trim(std::string_view text)
        {
            constexpr std::string_view spaces = " \t\r";
            const auto start = text.find_first_not_of(spaces);
            return start == text.npos ? std::string_view{} :
                text.substr(start, text.find_last_not_of(spaces) - start + 1);
        }

        std::string_view FileName(std::string_view path)
        {
            const auto slash = path.find_last_of("/\\");
            if (slash != path.npos) path.remove_prefix(slash + 1);
            if (path.size() >= 4 && _strnicmp(path.data() + path.size() - 4, ".dds", 4) == 0)
                path.remove_suffix(4);
            return path;
        }

        std::string_view MaskKey(std::string_view path)
        {
            path = Trim(path);
            if (path.size() >= 5 && _strnicmp(path.data(), "data", 4) == 0 &&
                (path[4] == '/' || path[4] == '\\')) path.remove_prefix(5);
            if (path.size() >= 4 && _strnicmp(path.data() + path.size() - 4, ".dds", 4) == 0)
                path.remove_suffix(4);
            return path;
        }

        const MaterialSettings* FindMaterial(const Settings& source, std::string_view path)
        {
            if (path.empty()) return nullptr;
            const auto key = MaskKey(path);
            const auto name = FileName(Trim(path));
            const MaterialSettings* fallback = nullptr;
            for (auto it = source.materials.rbegin(); it != source.materials.rend(); ++it) {
                const auto& entry = *it;
                const auto requested = MaskKey(entry.mask.data());
                if (requested.empty()) continue;
                if (requested.find_first_of("/\\") == requested.npos) {
                    if (!fallback && requested.size() == name.size() && _strnicmp(requested.data(), name.data(), name.size()) == 0)
                        fallback = &entry;
                } else if (requested.size() == key.size() && std::equal(requested.begin(), requested.end(), key.begin(),
                    [](unsigned char a, unsigned char b) {
                        const auto fold = [](unsigned char c) {
                            if (c == '\\') return static_cast<unsigned char>('/');
                            return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
                        };
                        return fold(a) == fold(b);
                    })) {
                    return &entry;
                }
            }
            return fallback;
        }

        template<std::size_t N>
        void ReadValue(const std::array<Control, N>& fields, std::array<float, N>& values,
            std::string_view key, std::string_view raw)
        {
            for (std::size_t index = 0; index < N; ++index) {
                if (key != fields[index].key) continue;
                float value = 0.f;
                if (raw.empty()) return;
                const auto end = raw.data() + raw.size();
                const auto result = std::from_chars(raw.data(), end, value);
                if (result.ec == std::errc{} && result.ptr == end && std::isfinite(value))
                    values[index] = std::clamp(value, fields[index].minimum, fields[index].maximum);
                return;
            }
        }

        std::optional<Settings> ReadSettings()
        {
            Settings result;
            std::ifstream input(iniPath);
            if (!input) return std::nullopt;
            std::string section, line;
            MaterialSettings* material = nullptr;
            while (std::getline(input, line)) {
                auto entry = Trim(line);
                if (entry.size() >= 2 && entry.front() == '[' && entry.back() == ']') {
                    section.assign(entry.substr(1, entry.size() - 2));
                    material = nullptr;
                    if (section == "Material" || section.starts_with("Material."))
                        material = &result.materials.emplace_back();
                    continue;
                }
                const auto separator = entry.find('=');
                if (separator == entry.npos) continue;
                const auto key = Trim(entry.substr(0, separator));
                const auto raw = Trim(entry.substr(separator + 1));
                for (std::size_t index = 0; index < sceneKeys.size(); ++index) {
                    if (section == sceneKeys[index]) ReadValue(sceneControls, result.scene[index], key, raw);
                }
                if (section == "Wetness") ReadValue(wetnessControls, result.wetness, key, raw);
                if (section == "Surface") ReadValue(surfaceControls, result.surface, key, raw);
                if (section == "Probe") {
                    if (key == "Enabled") result.dynamicProbe = raw == "1";
                    else ReadValue(probeControls, result.probe, key, raw);
                }
                if (material) {
                    auto* path = key == "Mask" ? &material->mask :
                        key == "FuzzMap" ? &material->fuzzMap :
                        key == "CoatColorMap" ? &material->coatColorMap :
                        key == "CoatNormalMap" ? &material->coatNormalMap : nullptr;
                    if (!path) ReadValue(materialControls, material->values, key, raw);
                    else if (raw.size() < path->size()) {
                        path->fill(0);
                        std::copy(raw.begin(), raw.end(), path->begin());
                    }
                }
            }
            if (input.bad()) return std::nullopt;
            return result;
        }

        template<std::size_t N>
        void WriteValues(std::ofstream& output, const std::array<Control, N>& fields,
            const std::array<float, N>& values)
        {
            for (std::size_t index = 0; index < N; ++index) {
                char value[32]{};
                const auto result = std::to_chars(value, value + sizeof(value), values[index]);
                output << fields[index].key << '=';
                output.write(value, result.ptr - value);
                output << '\n';
            }
        }

        bool SaveSettings(const Settings& values)
        {
            std::ofstream output(tempPath, std::ios::trunc);
            if (!output) return false;
            for (std::size_t index = 0; index < sceneKeys.size(); ++index) {
                output << '[' << sceneKeys[index] << "]\n";
                WriteValues(output, sceneControls, values.scene[index]);
            }
            output << "[Surface]\n";
            WriteValues(output, surfaceControls, values.surface);
            output << "[Wetness]\n";
            WriteValues(output, wetnessControls, values.wetness);
            for (std::size_t index = 0; index < values.materials.size(); ++index) {
                const auto& material = values.materials[index];
                output << "[Material." << index + 1 << "]\nMask=" << material.mask.data() << '\n'
                    << "FuzzMap=" << material.fuzzMap.data() << '\n'
                    << "CoatColorMap=" << material.coatColorMap.data() << '\n'
                    << "CoatNormalMap=" << material.coatNormalMap.data() << '\n';
                WriteValues(output, materialControls, material.values);
            }
            output << "[Probe]\nEnabled=" << (values.dynamicProbe ? '1' : '0') << '\n';
            WriteValues(output, probeControls, values.probe);
            output.close();
            if (output && MoveFileExA(tempPath, iniPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
            DeleteFileA(tempPath);
            return false;
        }

        float SmoothStep(float start, float end, float hour)
        {
            const auto x = std::clamp((hour - start) / (end - start), 0.f, 1.f);
            return x * x * (3.f - 2.f * x);
        }

        enum class SceneKind { unavailable, interior, exterior };

        struct Scene
        {
            float hour = 12.f;
            SceneKind kind = SceneKind::unavailable;
        };

        Scene ReadScene()
        {
            const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));

            const auto* player = *reinterpret_cast<const void* const*>(base + playerRva);
            const auto* cell = player ? Field<const void*>(player, 0x60) : nullptr;
            const auto kind = !cell ? SceneKind::unavailable :
                (Field<std::uint16_t>(cell, 0x40) & 1) ? SceneKind::interior : SceneKind::exterior;
            const auto* calendar = *reinterpret_cast<const void* const*>(base + calendarRva);
            const auto* gameHour = calendar ? Field<const void*>(calendar, 0x20) : nullptr;
            const float hour = gameHour ? Field<float>(gameHour, 0x34) : 12.f;
            return {std::isfinite(hour) ? std::clamp(hour, 0.f, 24.f) : 12.f,
                kind};
        }

        float RainIntensity()
        {
            using SkyGetter = const void* (*)();
            const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
            const auto* sky = reinterpret_cast<SkyGetter>(base + skyGetterRva)();
            if (!sky) return 0.f;
            const auto* current = Field<const void*>(sky, 0x48);
            const auto* previous = Field<const void*>(sky, 0x50);
            const float blend = Field<float>(sky, 0x1b8);
            if (!std::isfinite(blend)) return 0.f;
            const auto rainy = [](const void* weather) {
                return weather && (Field<std::uint8_t>(weather, 0x66f) & 4);
            };
            if (rainy(current) && rainy(previous)) return 1.f;
            if (rainy(current)) {
                const float start = Field<std::uint8_t>(current, 0x66a) / 255.f;
                return SmoothStep(std::min(start, 0.99f), 1.f, blend);
            }
            if (rainy(previous)) {
                const float end = Field<std::uint8_t>(previous, 0x66b) / 255.f;
                return 1.f - SmoothStep(0.f, std::max(0.01f, end), blend);
            }
            return 0.f;
        }

        struct MenuApi
        {
            void (*text)(const char*, const char*) = nullptr;
            bool (*slider)(const char*, float*, float, float, const char*, int) = nullptr;
            bool (*smallButton)(const char*) = nullptr;
            bool (*checkbox)(const char*, bool*) = nullptr;
            bool (*header)(const char*, int) = nullptr;
            bool (*input)(const char*, char*, std::size_t, int, void*, void*) = nullptr;
            void (*sameLine)(float, float) = nullptr;
            void (*pushId)(const char*) = nullptr;
            void (*popId)() = nullptr;
        } ui;

        template<std::size_t N>
        void DrawSliders(const std::array<Control, N>& controls, std::array<float, N>& values, bool help,
            std::size_t first = 0, std::size_t last = N)
        {
            for (std::size_t index = first; index < last; ++index) {
                const auto& control = controls[index];
                ui.pushId(control.key);
                ui.slider(control.label, &values[index], control.minimum, control.maximum, "%.2f", 1 << 4);
                if (!std::isfinite(values[index])) values[index] = control.initial;
                values[index] = std::clamp(values[index], control.minimum, control.maximum);
                ui.sameLine(0.f, -1.f);
                if (ui.smallButton("重置")) values[index] = control.initial;
                if (help && control.help) ui.text(control.help, nullptr);
                ui.popId();
            }
        }

        void DrawPath(const char* label, std::array<char, 256>& path)
        {
            if (ui.input(label, path.data(), path.size(), 0, nullptr, nullptr)) {
                const auto end = std::find(path.begin(), path.end(), '\0');
                std::fill(end, path.end(), '\0');
            }
        }

        void RenderMenu()
        {
            static bool logged = false;
            if (!logged) {
                logged = true;
                writeLog("NativePBR: rendered Lighting menu.\n");
            }

            Settings edited;
            bool preview;
            {
                const std::lock_guard lock(settingsMutex);
                edited = settings;
                preview = bypass.load(std::memory_order_relaxed);
            }
            const Scene scene = ReadScene();
            char sceneText[128]{};
            std::snprintf(sceneText, sizeof(sceneText), "游戏时间 %.2f h  |  %s",
                static_cast<double>(scene.hour), scene.kind == SceneKind::interior ? "室内" : scene.kind == SceneKind::exterior ? "户外" : "场景未就绪");
            ui.text(sceneText, nullptr);
            ui.checkbox("暂时切回基础 PBR (A/B)", &preview);
            static bool parameterHelp = false;
            ui.checkbox("显示参数说明", &parameterHelp);
            if (ui.header("动态反射与环境光", 1 << 5)) {
                ui.checkbox("启用动态环境探针", &edited.dynamicProbe);
                if (preview) ui.text("A/B 对照期间暂停探针采集和采样。", nullptr);
                else if (edited.dynamicProbe) ui.text("装备进入主场景后自动采集。", nullptr);
                if (edited.dynamicProbe) DrawSliders(probeControls, edited.probe, parameterHelp);
            }
            for (std::size_t index = 0; index < sceneKeys.size(); ++index) {
                ui.pushId(sceneKeys[index]);
                if (ui.header(sceneTitles[index], index == 0 ? 1 << 5 : 0))
                    DrawSliders(sceneControls, edited.scene[index], parameterHelp);
                ui.popId();
            }
            if (ui.header("材质与光源", 0)) DrawSliders(surfaceControls, edited.surface, parameterHelp);
            if (ui.header("装备湿润与雨水", 0)) DrawSliders(wetnessControls, edited.wetness, parameterHelp);
            static std::size_t materialIndex = 0;
            static unsigned materialEditorGeneration = 0;
            if (ui.header("多材质覆盖", 0)) {
                if (ui.smallButton("新增材质")) {
                    edited.materials.emplace_back();
                    materialIndex = edited.materials.size() - 1;
                }
                if (edited.materials.empty()) {
                    ui.text("新增材质后可指定遮罩路径并单独调节。", nullptr);
                } else {
                    materialIndex = std::min(materialIndex, edited.materials.size() - 1);
                    ui.sameLine(0.f, -1.f);
                    if (ui.smallButton("上一项") && materialIndex > 0) --materialIndex;
                    ui.sameLine(0.f, -1.f);
                    if (ui.smallButton("下一项") && materialIndex + 1 < edited.materials.size()) ++materialIndex;
                    ui.sameLine(0.f, -1.f);
                    if (ui.smallButton("移除当前项")) {
                        edited.materials.erase(edited.materials.begin() + static_cast<std::ptrdiff_t>(materialIndex));
                        if (materialIndex > 0 && materialIndex == edited.materials.size()) --materialIndex;
                        ++materialEditorGeneration;
                    }
                }
                if (!edited.materials.empty()) {
                    if (edited.materials.size() > 1 && ui.header("选择材质", 0)) {
                        for (std::size_t index = 0; index < edited.materials.size(); ++index) {
                            const auto name = FileName(Trim(edited.materials[index].mask.data()));
                            const auto id = std::to_string(index + 1);
                            const auto label = id + (index == materialIndex ? " [当前] " : " ") +
                                (name.empty() ? "未填写遮罩" : std::string(name));
                            ui.pushId(id.c_str());
                            if (ui.smallButton(label.c_str())) materialIndex = index;
                            ui.popId();
                        }
                    }
                    char label[96]{};
                    std::snprintf(label, sizeof(label), "材质 %zu / %zu", materialIndex + 1, edited.materials.size());
                    ui.text(label, nullptr);
                    auto& material = edited.materials[materialIndex];
                    const auto rowId = std::to_string(materialEditorGeneration) + '/' + std::to_string(materialIndex);
                    ui.pushId(rowId.c_str());
                    DrawPath("遮罩路径", material.mask);
                    if (parameterHelp) ui.text("Data 相对路径优先。仅填写文件名时可匹配不同目录的同名遮罩。", nullptr);
                    DrawSliders(materialControls, material.values, parameterHelp, 0, 3);
                    if (ui.header("绒毛", 0)) {
                        DrawPath("绒毛贴图", material.fuzzMap);
                        DrawSliders(materialControls, material.values, parameterHelp, 3, 5);
                        DrawSliders(materialControls, material.values, parameterHelp, 12, 15);
                    }
                    if (ui.header("微闪与散射", 0)) {
                        DrawSliders(materialControls, material.values, parameterHelp, 5, 6);
                        DrawSliders(materialControls, material.values, parameterHelp, 9, 12);
                        DrawSliders(materialControls, material.values, parameterHelp, 15, 17);
                    }
                    if (ui.header("镜面与清漆", 0)) {
                        DrawPath("清漆颜色与覆盖图", material.coatColorMap);
                        DrawPath("清漆法线与粗糙度图", material.coatNormalMap);
                        DrawSliders(materialControls, material.values, parameterHelp, 6, 9);
                        DrawSliders(materialControls, material.values, parameterHelp, 17);
                    }
                    ui.popId();
                }
            }
            if (ui.smallButton("恢复全部默认")) {
                edited = {};
                materialIndex = 0;
                ++materialEditorGeneration;
                preview = false;
                saveStatus = "已恢复默认值。保存后可在下次启动时沿用。";
            }
            ui.sameLine(0.f, -1.f);
            if (ui.smallButton("读取已保存设置")) {
                if (auto loaded = ReadSettings()) {
                    savedSettings = edited = std::move(*loaded);
                    materialIndex = 0;
                    ++materialEditorGeneration;
                    preview = false;
                    saveStatus = "已读取磁盘设置。";
                } else {
                    saveStatus = "读取失败。当前设置已保留。";
                }
            }
            ui.sameLine(0.f, -1.f);
            if (ui.smallButton("保存设置")) {
                if (SaveSettings(edited)) {
                    savedSettings = edited;
                    saveStatus = "已保存 NativePBR.ini。";
                } else {
                    saveStatus = "保存失败，请检查 MO2 输出目录。";
                }
            }
            if (edited != savedSettings) ui.text("有未保存的设置", nullptr);
            if (*saveStatus) ui.text(saveStatus, nullptr);
            {
                const std::lock_guard lock(settingsMutex);
                if (settings != edited || bypass.load(std::memory_order_relaxed) != preview) {
                    settings = std::move(edited);
                    bypass.store(preview, std::memory_order_relaxed);
                    probeTransitionMs.store(static_cast<unsigned>(settings.probe[2] * 1000.f + 0.5f), std::memory_order_relaxed);
                    probeRequested.store(settings.dynamicProbe && !preview, std::memory_order_relaxed);
                    settingsRevision.fetch_add(1, std::memory_order_release);
                }
            }
        }

        template<class T>
        bool Load(HMODULE module, const char* name, T& result)
        {
            // GetProcAddress returns a generic function pointer.
#pragma warning(suppress: 4191)
            result = reinterpret_cast<T>(GetProcAddress(module, name));
            return result != nullptr;
        }
    }

    void InitializeLightingSettings()
    {
        settings = ReadSettings().value_or(Settings{});
        savedSettings = settings;
        probeTransitionMs.store(static_cast<unsigned>(settings.probe[2] * 1000.f + 0.5f), std::memory_order_relaxed);
        probeRequested.store(settings.dynamicProbe, std::memory_order_relaxed);
    }

    bool MaterialPreviewBypassed()
    {
        return bypass.load(std::memory_order_relaxed);
    }

    unsigned ProbeTransitionMilliseconds()
    {
        return probeTransitionMs.load(std::memory_order_relaxed);
    }

    bool DynamicProbeRequested()
    {
        return probeRequested.load(std::memory_order_relaxed);
    }

    void RegisterLightingMenu(void (*log)(const char*))
    {
        if (registered) return;
        const auto module = GetModuleHandleW(L"SKSEMenuFramework.dll");
        if (!module) {
            log("NativePBR: SKSE Menu Framework unavailable; INI tuning stays active.\n");
            return;
        }
        void (*addItem)(const char*, void (*)()) = nullptr;
        if (!Load(module, "AddSectionItem", addItem) || !Load(module, "igTextUnformatted", ui.text) ||
            !Load(module, "igSliderFloat", ui.slider) || !Load(module, "igSmallButton", ui.smallButton) ||
            !Load(module, "igCheckbox", ui.checkbox) || !Load(module, "igCollapsingHeader_TreeNodeFlags", ui.header) ||
            !Load(module, "igInputText", ui.input) || !Load(module, "igSameLine", ui.sameLine) ||
            !Load(module, "igPushID_Str", ui.pushId) || !Load(module, "igPopID", ui.popId)) {
            log("NativePBR: SKSE Menu Framework exports are incompatible; INI tuning stays active.\n");
            return;
        }
        writeLog = log;
        registered = true;
        addItem("NativePBR/光照与材质", RenderMenu);
        log("NativePBR: registered Lighting menu with SKSE Menu Framework.\n");
    }

    bool HasLightingAdjustment(const LightingValues& values, bool includeSurfaceLayers)
    {
        const auto end = includeSurfaceLayers ? values.end() : values.begin() + 10;
        return !std::equal(values.begin(), end, neutral.begin());
    }

    LightingValues GetLightingValues(std::string_view maskPath, MaterialMaps* maps)
    {
        struct Snapshot
        {
            Settings settings;
            LightingValues values = neutral;
            ULONGLONG expires = 0;
            ULONGLONG lastRefresh = 0;
            std::uint64_t revision = 0;
            float moisture = 0.f;
            bool bypass = false;
        };
        thread_local Snapshot snapshot;
        const auto now = GetTickCount64();
        const auto revision = settingsRevision.load(std::memory_order_acquire);
        if (now >= snapshot.expires || snapshot.revision != revision) {
            const float elapsed = snapshot.expires ?
                std::min(0.25f, float(now - snapshot.lastRefresh) * 0.001f) : 0.033f;
            snapshot.lastRefresh = now;
            snapshot.expires = now + 33;
            if (snapshot.revision != revision) {
                const std::lock_guard lock(settingsMutex);
                snapshot.settings = settings;
                snapshot.bypass = bypass.load(std::memory_order_relaxed);
                snapshot.revision = settingsRevision.load(std::memory_order_relaxed);
            }
            snapshot.values = neutral;
            if (!snapshot.bypass) {
                const auto scene = ReadScene();
                const auto& day = snapshot.settings.scene[0];
                const auto& night = snapshot.settings.scene[1];
                if (scene.kind == SceneKind::interior) {
                    const auto& interior = snapshot.settings.scene[2];
                    std::copy_n(interior.begin(), 3, snapshot.values.begin());
                    snapshot.values[15] = interior[3];
                } else if (scene.kind == SceneKind::exterior) {
                    const float weight = SmoothStep(5.f, 8.f, scene.hour) * (1.f - SmoothStep(17.f, 20.f, scene.hour));
                    const float step = std::round(weight * 32.f) / 32.f;
                    for (std::size_t index = 0; index < 3; ++index)
                        snapshot.values[index] = std::lerp(night[index], day[index], step);
                    snapshot.values[15] = std::lerp(night[3], day[3], step);
                }
                if (scene.kind == SceneKind::exterior && snapshot.settings.wetness[0] > 0.f) {
                    const float rain = RainIntensity();
                    const float delta = rain - snapshot.moisture;
                    snapshot.moisture += std::clamp(delta, -elapsed / 35.f, elapsed / 3.f);
                    // Quantize only the material constants so a drying transition reuses the SRV cache.
                    snapshot.values[10] = std::round(16.f * snapshot.moisture * snapshot.settings.wetness[0]) / 16.f;
                    snapshot.values[11] = std::round(16.f * rain * snapshot.settings.wetness[1]) / 16.f;
                    snapshot.values[28] = std::round(16.f * rain * snapshot.settings.wetness[2]) / 16.f;
                    if (snapshot.values[10] > 0.f) snapshot.values[29] = snapshot.settings.wetness[3];
                    if (snapshot.values[10] > 0.f || snapshot.values[11] > 0.f || snapshot.values[28] > 0.f)
                        snapshot.values[30] = snapshot.settings.wetness[4];
                } else {
                    snapshot.moisture = 0.f;
                }
                snapshot.values[16] = snapshot.settings.probe[0];
                snapshot.values[31] = snapshot.settings.probe[1];
                std::copy_n(snapshot.settings.surface.begin(), 7, snapshot.values.begin() + 3);
                snapshot.values[27] = snapshot.settings.surface[7];
            }
        }

        if (maps) *maps = {};
        auto result = snapshot.values;
        const auto* material = snapshot.bypass ? nullptr : FindMaterial(snapshot.settings, maskPath);
        if (material) {
            result[0] = std::clamp(result[0] + material->values[0], -2.f, 2.f);
            result[1] = std::min(3.f, result[1] * material->values[1]);
            result[12] = material->values[3];
            result[13] = material->values[5];
            result[17] = material->values[6];
            result[18] = material->values[7];
            if (result[18] > 0.f) {
                result[19] = material->values[8];
                std::copy_n(material->values.begin() + 17, 4, result.begin() + 32);
                if (maps) {
                    maps->coatColor = Trim(material->coatColorMap.data());
                    maps->coatNormal = Trim(material->coatNormalMap.data());
                }
            }
            if (result[12] > 0.f) {
                result[14] = material->values[4];
                std::copy_n(material->values.begin() + 12, 3, result.begin() + 23);
                if (maps) maps->fuzz = Trim(material->fuzzMap.data());
            }
            if (result[13] > 0.f)
                std::copy_n(material->values.begin() + 9, 3, result.begin() + 20);
            result[26] = material->values[15] > 0.f ?
                material->values[15] : -material->values[16];
            result[4] = std::clamp(result[4] + material->values[2], -0.35f, 0.35f);
        }
        return result;
    }
}
