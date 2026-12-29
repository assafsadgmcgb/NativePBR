#include "../src/PackedStem.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "LightingSettings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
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
        enum class EnbStartupMode { unknown, absent, immediate, preserving };
        std::atomic<EnbStartupMode> enbStartupMode{EnbStartupMode::unknown};
        constexpr char materialDirectory[] = "Data/SKSE/Plugins/NativePBR/Materials";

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
            Control{"PointEmitterRadius", "点灯发光半径", 2.f, 0.f, 32.f, "世界单位。0 保留旧点光高光，半径独立于灯光衰减范围。"},
            Control{"AOCavityFill", "深凹处间接光保留", 0.12f, 0.f, 0.5f, "仅影响命名 PBR 材质。0 按贴图原值遮蔽。"},
            Control{"LegacyCubeMipBias", "旧立方图模糊偏移", 0.f, -2.f, 2.f, "仅影响旧 LDR 立方图的镜面采样。"},
            Control{"SpecularAA", "镜面抗闪烁强度", 1.15f, 0.f, 2.f, "调整命名 PBR 材质的法线方差过滤，1 为原强度。"},
            Control{"ColoredMetalDirectCalibration", "有色金属直射能量校准", 0.f, 0.f, 1.f, "实验选项。使用运行时 DFG 与平均菲涅耳校准有色金属直射镜面能量。"},
            Control{"ContinuousPointEmitter", "连续点灯高光", 1.f, 0.f, 1.f, "实验选项。有限半径由零增加时平滑衔接原灯光高光。"},
            Control{"PreserveHighlightHue", "最终限幅保留高光颜色", 1.f, 0.f, 1.f, "超出最终输出上限时按相同比例缩放 RGB 通道。"},
            Control{"DarkMetalReflection", "暗处金属反射", 0.65f, 0.f, 1.f, "控制低照度下的金属反射补偿。0 关闭补偿，环境变亮时自动淡出。"},
        };
        constexpr std::array probeControls{
            Control{"SpecularWeight", "动态镜面混合强度", 1.f, 0.f, 1.f, "已采集方向与静态环境贴图混合，0 使用静态路径。"},
            Control{"RadianceEV", "探针辐射亮度 (EV)", 0.f, -2.f, 2.f, "同时标定探针镜面与漫反射辐射，+1 为两倍。与 ENB 曝光独立。"},
            Control{"TransitionSeconds", "反射过渡时间（秒）", 0.45f, 0.f, 1.f, "启用、关闭以及重建探针时，逐渐切换动态与静态反射。0 使用即时切换。"},
            Control{"CaptureInterval", "探针更新间隔（秒）", 0.20f, 0.10f, 0.80f, "延长间隔可减少采集和预滤波开销。"},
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
        constexpr std::array skyVolumeControls{
            Control{"MinX", "", 0.f, -1e7f, 1e7f, ""}, Control{"MinY", "", 0.f, -1e7f, 1e7f, ""},
            Control{"MinZ", "", 0.f, -1e7f, 1e7f, ""}, Control{"MaxX", "", 0.f, -1e7f, 1e7f, ""},
            Control{"MaxY", "", 0.f, -1e7f, 1e7f, ""}, Control{"MaxZ", "", 0.f, -1e7f, 1e7f, ""},
            Control{"FadeDistance", "", 64.f, 1.f, 1e5f, ""},
        };

        // The first 25 entries retain the 0.42 INI and menu order.
        constexpr std::size_t materialParameterCount = 46;
        struct MaterialSettings
        {
            std::array<float, materialParameterCount> values{0.f, 1.f, 0.f, 0.f, 0.45f, 0.f, 0.04f, 0.f, 0.2f,
                192.f, 0.1f, 0.25f, 1.f, 1.f, 1.f, 0.f, 0.f, 1.f, 1.f, 1.f, 0.04f, 1.f, 0.f, -1.f, -1.f,
                0.f, 1.f, 1.f, -1.f, 0.f, 0.f, 0.f, 0.08f, 0.5f, 0.f, 1.f, 0.f, -1.f, 0.f, -1.f, 0.f, 0.f, 0.f};
            std::bitset<materialParameterCount> specified;
            std::array<char, 256> mask{}, baseTexture{}, fuzzMap{}, coatColorMap{}, coatNormalMap{}, emissiveMap{}, bentNormalMap{}, skyMap{};
            bool operator==(const MaterialSettings&) const = default;
        };

        struct ImportedMaterials
        {
            std::map<std::string, MaterialSettings, std::less<>> exact;
            std::vector<MaterialSettings> patterns;
        };

        struct SkyVolume
        {
            std::uint32_t cell = 0;
            std::array<float, 7> bounds{0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 64.f};
            std::string reflectionMap;
            bool operator==(const SkyVolume&) const = default;
        };

        struct Settings
        {
            std::array<std::array<float, 4>, 3> scene{{{0.f, 1.f, 0.f, 0.f}, {0.f, 1.f, 0.f, 0.f}, {0.f, 1.f, 0.f, 0.f}}};
            std::array<float, surfaceControls.size()> surface{
                1.f, 0.f, 1.f, 1.f, 1.f, 0.f, 1.f, 0.f, surfaceControls[8].initial, 0.12f, 0.f, surfaceControls[11].initial, 0.f, surfaceControls[13].initial, surfaceControls[14].initial, surfaceControls[15].initial};
            std::array<float, 4> probe{1.f, 0.f, 0.45f, 0.20f};
            std::array<float, 5> wetness{};
            std::vector<SkyVolume> skyVolumes;
            std::vector<MaterialSettings> materials;
            std::shared_ptr<const ImportedMaterials> importedMaterials;
            bool dynamicProbe = false;
            bool probeReprojection = true;
            bool automaticEffects = true;
            unsigned sceneOutput = 0;
            bool forceManualBaseSrgb = false;
            bool separateVertexOcclusion = false;
            bool exteriorFill = true, exteriorAA = true, expandedMeshLights = true;
            bool enbCube = true;
            bool enbExposure = true, enbIndirect = true, enbFilter = true;
            bool enbGgx = true, enbLamp = true, enbMaterials = true;
            bool enbAmbient = true, enbSky = true, enbIbl = true;
            bool preserveEnbShaders = true;
            bool lamplighterMaterialRoute = true;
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
            Control{"EmissiveStrength", "自发光强度", 1.f, 0.f, 16.f, "独立自发光贴图的线性倍率。"},
            Control{"Anisotropy", "各向异性", 0.f, -0.8f, 0.8f, "按贴图切线方向拉长直接高光。正负值互换高光方向。"},
            Control{"ReflectionScaleOverride", "绝对反射倍率", -1.f, -1.f, 3.f, "-1 沿用 NIF，0 关闭环境反射，正值替换旧材质的绝对反射倍率。"},
            Control{"AOCavityFill", "材质深凹处间接光保留", -1.f, -1.f, 0.5f, "负值沿用全局设置。0 按原遮罩遮蔽，其余值保留少量已存在的间接光。"},
            Control{"RmaosMode", "RMAOS Alpha 解释", 0.f, 0.f, 1.f, "0 使用 NativePBR 倍率，1 使用 CS 的绝对介电反射率。"},
            Control{"RoughnessMultiplier", "贴图粗糙度乘数", 1.f, 0.f, 4.f, "先缩放贴图粗糙度，再应用偏移。"},
            Control{"RmaosSpecularMultiplier", "CS 介电反射率乘数", 1.f, 0.f, 4.f, "仅在 CS 模式下缩放 RMAOS Alpha。"},
            Control{"DiffuseProbeWeight", "静态漫反射探针权重", -1.f, -1.f, 1.f, "负值使用旧材质行为。0 至 1 独立于镜面倍率。"},
            Control{"ScalarAOMode", "标量镜面 AO 模式", 0.f, 0.f, 1.f, "1 使用 CS 风格标量镜面 AO 和原始遮蔽。"},
            Control{"SkyReflection", "室外天空反射权重", 0.f, 0.f, 1.f, "天空贴图使用线性预滤波 HDR，权重代表局部天空可见度。"},
            Control{"WaterFilm", "湿润水膜覆盖", 0.f, 0.f, 1.f, "随天气湿润生效的独立水膜。0 沿用旧湿润效果。"},
            Control{"WaterRoughness", "水膜粗糙度", 0.08f, 0.045f, 1.f, "控制水膜高光的宽度。"},
            Control{"Porosity", "吸水率", 0.5f, 0.f, 1.f, "水膜模式下非金属基底的雨水吸收量。"},
            Control{"EnvironmentMipMode", "环境立方图类型", 0.f, 0.f, 2.f, "0 自动，1 GGX 预滤波，2 旧反射图案。"},
            Control{"EnvironmentMipCurve", "立方图粗糙度曲线", 1.f, 0.25f, 4.f, "静态立方图的感知粗糙度指数。1 为线性 mip 分布。"},
            Control{"BaseColorSpace", "底色输入色彩空间", 0.f, 0.f, 2.f, "0 自动，1 线性，2 sRGB。此设置独立于 ENB 输出编码。"},
            Control{"RmaosAlphaOverride", "RMAOS Alpha 覆盖", -1.f, -1.f, 1.f, "负值读取 DDS 原值，其余值用于无独立 Alpha 的 CS 资源。"},
            Control{"SkyProbeOcclusion", "探针深度遮蔽天空反射", 0.f, 0.f, 1.f, "使用动态探针的已观测深度。缺少数据时保留材质设定的天空反射。"},
            Control{"SpecularAA", "材质镜面抗闪烁强度", -1.f, -1.f, 2.f, "负值沿用全局设置。0 关闭运行时方差过滤。"},
            Control{"BakedNormalVariance", "基底粗糙度已烘焙法线方差", 0.f, 0.f, 1.f, "设为 1 时保留几何抗闪烁，避免在基底上重复加入贴图法线方差。"},
            Control{"SkyDiffuseWeight", "天空漫反射权重", 0.f, 0.f, 1.f, "室外或已配置的室内 SkyVolume 使用 SkyMap 最粗一级的辐照度。需要 GGX 预滤波 HDR。"},
            Control{"LocalReflection", "局部反射视差校正", 0.f, 0.f, 1.f, "在 SkyVolume 内校正材质 HDR 环境立方图。立方图应从箱体中心采集。"},
            Control{"IndirectDiffuseEV", "间接漫反射 (EV)", 0.f, -4.f, 4.f, "仅调整该 PBR 材质的间接漫反射。+1 翻倍；不会提亮直射、自发光或没有漫反射的纯金属。"},
            Control{"IndirectSpecularEV", "间接镜面反射 (EV)", 0.f, -4.f, 4.f, "仅调整该材质的环境镜面反射（含清漆、水膜）。-1 减半；不改粗糙度或直射高光。"},
            Control{"IndependentWetLayers", "湿润分层模式", 0.f, 0.f, 1.f, "0 保留旧湿润；1 让吸水率与水膜各自生效，不用基底粗糙度伪造水膜。"} ,
        };
        std::mutex settingsMutex;
        Settings settings;
        Settings savedSettings;
        std::atomic_uint64_t settingsRevision{1};
        std::atomic_bool bypass{false};
        std::atomic_bool probeRequested{false};
        std::atomic_uint probeTransitionMs{450};
        std::atomic_uint probeCaptureMs{200};
        std::atomic_bool probeReprojectionEnabled{true};
        std::atomic_uint sceneOutputPolicy{0};
        std::atomic_bool forceManualBaseSrgb{false};
        std::atomic_bool separateVertexOcclusion{false};
        std::atomic_bool lamplighterRouteEnabled{true};
        std::atomic<RouteStatus> lamplighterRouteStatus{RouteStatus::missing};
        std::atomic_uint materialDebugView{0};
        bool registered = false;
        const char* saveStatus = "";
        struct MaterialDiagnosticSample
        {
            std::array<char, 256> mask{}, base{}, environment{};
            ULONGLONG lastUpdate = 0;
            unsigned technique = 0;
            const char* state = "";
            const char* reflection = "";
            const char* emission = "";
            float scale = 0.f, probeWeight = 0.f;
            std::optional<PbrDrawDiagnostic> pbr;
        };
        struct MaterialDiagnostic : MaterialDiagnosticSample
        {
            std::mutex mutex;
            std::atomic_bool enabled{false};
            std::array<char, 256> filter{};
        } diagnostic;

        bool DiagnosticIsFresh(const MaterialDiagnosticSample& sample, ULONGLONG now)
        {
            return sample.lastUpdate != 0 && now >= sample.lastUpdate &&
                now - sample.lastUpdate <= 750 && *sample.state;
        }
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

        bool IniPathKey(std::string_view key)
        {
            return key == "Mask" || key == "BaseTexture" || key == "ReflectionMap" ||
                key == "EmissiveMap" || key == "FuzzMap" || key == "CoatColorMap" ||
                key == "CoatNormalMap" || key == "BentNormalMap" || key == "SkyMap";
        }

        // A semicolon attached to a path is legal. For an inline path comment
        // use whitespace before ';'; quote a path containing that sequence.
        std::string_view IniToken(std::string_view value, bool path)
        {
            bool quoted = false;
            for (std::size_t i = 0; i < value.size(); ++i) {
                if (path && value[i] == '"') quoted = !quoted;
                if (value[i] == ';' && !quoted && (!path || i == 0 || value[i - 1] == ' ' || value[i - 1] == '\t'))
                    return Trim(value.substr(0, i));
            }
            return Trim(value);
        }

        std::string_view IniPath(std::string_view token)
        {
            if (token.size() >= 2 && token.front() == '"' && token.back() == '"')
                return token.substr(1, token.size() - 2);
            return token;
        }

        std::string_view IniSection(std::string_view entry)
        {
            if (!entry.starts_with('[')) return {};
            const auto close = entry.find(']');
            if (close == entry.npos) return {};
            const auto tail = Trim(entry.substr(close + 1));
            return tail.empty() || tail.starts_with(';') ? entry.substr(1, close - 1) : std::string_view{};
        }

        std::string IniPathText(std::string_view value)
        {
            if (IniToken(value, true) != value) return '"' + std::string(value) + '"';
            return std::string(value);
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

        void ApplyNamedMaterialEffects(std::string_view maskPath, decltype(MaterialSettings::values)& values)
        {
            auto name = PackedStem(FileName(maskPath));
            const auto hasSuffix = [&](std::string_view suffix) {
                return name.size() >= suffix.size() &&
                    _strnicmp(name.data() + name.size() - suffix.size(), suffix.data(), suffix.size()) == 0;
            };
            if (hasSuffix("_rmaos")) name.remove_suffix(6);
            else if (hasSuffix("_mro") || hasSuffix("_orm")) name.remove_suffix(4);
            else return;

            // Only trailing authored tokens count. The rightmost scattering tag wins.
            for (;;) {
                const auto separator = name.rfind('_');
                if (separator == name.npos) break;
                const auto token = name.substr(separator);
                if (hasSuffix("_hair") || hasSuffix("_fur") || hasSuffix("_fuzz"))
                    values[3] = 0.35f;
                else if (hasSuffix("_clearcoat")) {
                    values[7] = 0.35f;
                    values[8] = 0.24f;
                } else if (hasSuffix("_glint"))
                    values[5] = 0.20f;
                else if (hasSuffix("_thin") || hasSuffix("_sss")) {
                    if (values[15] == 0.f && values[16] == 0.f)
                        values[hasSuffix("_thin") ? 15 : 16] = 0.25f;
                } else if (!hasSuffix("_height")) break;
                name.remove_suffix(token.size());
            }
        }

        auto MaterialParameters(std::string_view mask, bool automatic)
        {
            auto values = MaterialSettings{}.values;
            if (automatic) ApplyNamedMaterialEffects(mask, values);
            return values;
        }

        const MaterialSettings* FindMaterial(const std::vector<MaterialSettings>& materials, std::string_view path, std::string_view baseTexture)
        {
            if (path.empty()) return nullptr;
            const auto key = MaskKey(path);
            const auto name = FileName(Trim(path));
            const MaterialSettings* fallback = nullptr;
            const MaterialSettings* exact = nullptr;
            const auto baseKey = MaskKey(baseTexture);
            const auto samePath = [](std::string_view a, std::string_view b) {
                return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char left, unsigned char right) {
                    const auto fold = [](unsigned char c) {
                        if (c == '\\') return static_cast<unsigned char>('/');
                        return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + 'a' - 'A') : c;
                    };
                    return fold(left) == fold(right);
                });
            };
            for (auto it = materials.rbegin(); it != materials.rend(); ++it) {
                const auto& entry = *it;
                const auto requested = MaskKey(entry.mask.data());
                if (requested.empty()) continue;
                const bool filenameOnly = requested.find_first_of("/\\") == requested.npos;
                if (!samePath(requested, filenameOnly ? name : key)) continue;
                const auto requestedBase = MaskKey(entry.baseTexture.data());
                if (!requestedBase.empty()) {
                    if (samePath(requestedBase, baseKey)) return &entry;
                } else if (filenameOnly) {
                    if (!fallback) fallback = &entry;
                } else if (!exact) {
                    exact = &entry;
                }
            }
            return exact ? exact : fallback;
        }

        std::string_view ImportKey(std::string_view path, std::array<char, 256>& buffer)
        {
            const auto key = MaskKey(path);
            if (key.empty() || key.size() >= buffer.size()) return {};
            std::transform(key.begin(), key.end(), buffer.begin(), [](unsigned char value) {
                if (value == '\\') return '/';
                return static_cast<char>(value >= 'A' && value <= 'Z' ? value + ('a' - 'A') : value);
            });
            std::string_view normalized(buffer.data(), key.size());
            if (normalized.starts_with("textures/")) normalized.remove_prefix(9);
            return normalized;
        }

        const MaterialSettings* FindImportedMaterial(const Settings& configured, std::string_view mask,
            std::string_view base)
        {
            if (!configured.importedMaterials) return nullptr;
            const auto& imported = *configured.importedMaterials;
            std::array<char, 256> path;
            const auto key = ImportKey(mask, path);
            if (const auto found = imported.exact.find(key); found != imported.exact.end()) return &found->second;
            return FindMaterial(imported.patterns, mask, base);
        }

        template<std::size_t N>
        void ReadValue(const std::array<Control, N>& fields, std::array<float, N>& values,
            std::string_view key, std::string_view raw, std::bitset<N>* specified = nullptr)
        {
            for (std::size_t index = 0; index < N; ++index) {
                if (key != fields[index].key) continue;
                float value = 0.f;
                if (raw.empty()) return;
                const auto end = raw.data() + raw.size();
                const auto result = std::from_chars(raw.data(), end, value);
                if (result.ec == std::errc{} && result.ptr == end && std::isfinite(value)) {
                    values[index] = std::clamp(value, fields[index].minimum, fields[index].maximum);
                    if (specified) specified->set(index);
                }
                return;
            }
        }

        std::optional<Settings> ParseSettings(std::istream& input)
        {
            Settings result;
            std::string section, line;
            MaterialSettings* material = nullptr;
            SkyVolume* skyVolume = nullptr;
            while (std::getline(input, line)) {
                auto entry = Trim(line);
                if (entry.starts_with("\xef\xbb\xbf")) entry = Trim(entry.substr(3));
                if (const auto name = IniSection(entry); !name.empty()) {
                    section.assign(name);
                    material = nullptr;
                    skyVolume = nullptr;
                    if (section == "Material" || section.starts_with("Material."))
                        material = &result.materials.emplace_back();
                    if (section == "SkyVolume" || section.starts_with("SkyVolume."))
                        skyVolume = &result.skyVolumes.emplace_back();
                    continue;
                }
                if (entry.starts_with(';') || entry.starts_with('#')) continue;
                const auto separator = entry.find('=');
                if (separator == entry.npos) continue;
                const auto key = Trim(entry.substr(0, separator));
                const auto path = IniPathKey(key);
                const auto token = IniToken(entry.substr(separator + 1), path);
                const auto raw = path ? IniPath(token) : token;
                for (std::size_t index = 0; index < sceneKeys.size(); ++index) {
                    if (section == sceneKeys[index]) ReadValue(sceneControls, result.scene[index], key, raw);
                }
                if (section == "Wetness") ReadValue(wetnessControls, result.wetness, key, raw);
                if (section == "Surface") ReadValue(surfaceControls, result.surface, key, raw);
                if (skyVolume) {
                    if (key == "CellFormID" && !raw.empty()) {
                        auto hex = raw;
                        if (hex.starts_with("0x") || hex.starts_with("0X")) hex.remove_prefix(2);
                        std::uint32_t cell = 0;
                        const auto end = hex.data() + hex.size();
                        const auto parsed = std::from_chars(hex.data(), end, cell, 16);
                        if (parsed.ec == std::errc{} && parsed.ptr == end) skyVolume->cell = cell;
                    } else if (key == "ReflectionMap") {
                        skyVolume->reflectionMap.assign(raw);
                    } else {
                        ReadValue(skyVolumeControls, skyVolume->bounds, key, raw);
                    }
                }
                if (section == "Compatibility") {
                    if (raw == "0" || raw == "1") {
                        if (key == "NativeMeshLights") result.expandedMeshLights = raw == "1";
                        if (key == "ExteriorPbrFill") result.exteriorFill = raw == "1";
                        if (key == "UpscaledMaterialAA") result.exteriorAA = raw == "1";
                        if (key == "EnbExposureResponse") result.enbExposure = raw == "1";
                        if (key == "EnbIndirectBalance") result.enbIndirect = raw == "1";
                        if (key == "EnbGgxPrefilter") result.enbGgx = raw == "1";
                        if (key == "EnbLampEmitter") result.enbLamp = raw == "1";
                        if (key == "EnbMaterialBalance") result.enbMaterials = raw == "1";
                        if (key == "EnbScreenLighting") result.enbAmbient = raw == "1";
                        if (key == "EnbSkylightField") result.enbSky = raw == "1";
                        if (key == "EnbIblTint") result.enbIbl = raw == "1";
                        if (key == "EnbReflectionFilter") result.enbFilter = raw == "1";
                    }
                    if (key == "EnbDynamicCubemap" && (raw == "0" || raw == "1")) result.enbCube = raw == "1";
                    if (key == "PreserveEnbShaders" && (raw == "0" || raw == "1"))
                        result.preserveEnbShaders = raw == "1";
                    if (key == "LamplighterMaterialRoute" && (raw == "0" || raw == "1"))
                        result.lamplighterMaterialRoute = raw == "1";
                    if (key == "ForceManualBaseSrgb" && (raw == "0" || raw == "1"))
                        result.forceManualBaseSrgb = raw == "1";
                    if (key == "SeparateVertexOcclusion" && (raw == "0" || raw == "1"))
                        result.separateVertexOcclusion = raw == "1";
                    if (key == "AutomaticEffects" && (raw == "0" || raw == "1")) result.automaticEffects = raw == "1";
                    if (key == "SceneOutput" && (raw == "0" || raw == "1" || raw == "2"))
                        result.sceneOutput = static_cast<unsigned>(raw.front() - '0');
                }
                if (section == "Probe") {
                    if (key == "Enabled") result.dynamicProbe = raw == "1";
                    else if (key == "Reprojection" && (raw == "0" || raw == "1")) result.probeReprojection = raw == "1";
                    else ReadValue(probeControls, result.probe, key, raw);
                }
                if (material) {
                    auto* mapPath = key == "Mask" ? &material->mask :
                        key == "BaseTexture" ? &material->baseTexture :
                        key == "EmissiveMap" ? &material->emissiveMap :
                        key == "FuzzMap" ? &material->fuzzMap :
                        key == "CoatColorMap" ? &material->coatColorMap :
                        key == "CoatNormalMap" ? &material->coatNormalMap :
                        key == "BentNormalMap" ? &material->bentNormalMap :
                        key == "SkyMap" ? &material->skyMap : nullptr;
                    if (!mapPath) ReadValue(materialControls, material->values, key, raw, &material->specified);
                    else if (raw.size() < mapPath->size()) {
                        mapPath->fill(0);
                        std::copy(raw.begin(), raw.end(), mapPath->begin());
                    }
                }
            }
            if (input.bad()) return std::nullopt;
            return result;
        }

        std::optional<Settings> ReadSettingsFile(const std::filesystem::path& file)
        {
            std::ifstream input(file, std::ios::binary);
            return input ? ParseSettings(input) : std::nullopt;
        }

        std::optional<Settings> ReadSettings()
        {
            auto configured = ReadSettingsFile(iniPath);
            std::error_code error;
            std::vector<std::filesystem::path> files;
            for (std::filesystem::directory_iterator it(materialDirectory, error), end;
                 !error && it != end; it.increment(error)) {
                std::error_code entryError;
                if (it->path().extension() == ".ini" && it->is_regular_file(entryError)) files.push_back(it->path());
            }
            if (files.empty()) return configured;
            if (!configured && std::filesystem::exists(iniPath, error)) return std::nullopt;
            auto result = configured.value_or(Settings{});
            auto imported = std::make_shared<ImportedMaterials>();
            std::sort(files.begin(), files.end());
            for (const auto& file : files) {
                if (auto preset = ReadSettingsFile(file)) {
                    for (auto& material : preset->materials) {
                        std::array<char, 256> path;
                        const auto key = ImportKey(material.mask.data(), path);
                        if (key.starts_with("nativepbr/cs/") && !material.baseTexture[0])
                            imported->exact.insert_or_assign(std::string(key), std::move(material));
                        else imported->patterns.push_back(std::move(material));
                    }
                }
            }
            result.importedMaterials = std::move(imported);
            return result;
        }

        template<std::size_t N>
        void WriteValues(std::ostream& output, const std::array<Control, N>& fields,
            const std::array<float, N>& values, const std::bitset<N>* specified = nullptr)
        {
            for (std::size_t index = 0; index < N; ++index) {
                if (specified && !specified->test(index)) continue;
                char value[32]{};
                const auto result = std::to_chars(value, value + sizeof(value), values[index]);
                output << fields[index].key << '=';
                output.write(value, result.ptr - value);
                output << '\n';
            }
        }

        std::string SerializeSettings(const Settings& values)
        {
            std::ostringstream output;
            for (std::size_t index = 0; index < sceneKeys.size(); ++index) {
                output << '[' << sceneKeys[index] << "]\n";
                WriteValues(output, sceneControls, values.scene[index]);
            }
            output << "[Surface]\n";
            WriteValues(output, surfaceControls, values.surface);
            output << "[Wetness]\n";
            WriteValues(output, wetnessControls, values.wetness);
            for (std::size_t i = 0; i < values.skyVolumes.size(); ++i) {
                const auto& volume = values.skyVolumes[i];
                output << "[SkyVolume." << i + 1 << "]\nCellFormID=" << std::hex << volume.cell << std::dec << '\n';
                WriteValues(output, skyVolumeControls, volume.bounds);
                if (!volume.reflectionMap.empty()) output << "ReflectionMap=" << IniPathText(volume.reflectionMap) << '\n';
            }
            for (std::size_t index = 0; index < values.materials.size(); ++index) {
                const auto& material = values.materials[index];
                output << "[Material." << index + 1 << "]\nMask=" << IniPathText(material.mask.data()) << '\n'
                    << "BaseTexture=" << IniPathText(material.baseTexture.data()) << '\n'
                    << "EmissiveMap=" << IniPathText(material.emissiveMap.data()) << '\n'
                    << "FuzzMap=" << IniPathText(material.fuzzMap.data()) << '\n'
                    << "CoatColorMap=" << IniPathText(material.coatColorMap.data()) << '\n'
                    << "CoatNormalMap=" << IniPathText(material.coatNormalMap.data()) << '\n'
                    << "BentNormalMap=" << IniPathText(material.bentNormalMap.data()) << '\n'
                    << "SkyMap=" << IniPathText(material.skyMap.data()) << '\n';
                WriteValues(output, materialControls, material.values, &material.specified);
            }
            output << "[Probe]\nEnabled=" << (values.dynamicProbe ? '1' : '0') << '\n';
            output << "Reprojection=" << (values.probeReprojection ? '1' : '0') << '\n';
            WriteValues(output, probeControls, values.probe);
            output << "[Compatibility]\nAutomaticEffects=" << (values.automaticEffects ? '1' : '0')
                << "\nSceneOutput=" << values.sceneOutput
                << "\nForceManualBaseSrgb=" << (values.forceManualBaseSrgb ? '1' : '0')
                << "\nEnbExposureResponse=" << (values.enbExposure ? '1' : '0')
                << "\nEnbIndirectBalance=" << (values.enbIndirect ? '1' : '0')
                << "\nEnbGgxPrefilter=" << (values.enbGgx ? '1' : '0')
                << "\nEnbLampEmitter=" << (values.enbLamp ? '1' : '0')
                << "\nEnbMaterialBalance=" << (values.enbMaterials ? '1' : '0')
                << "\nEnbScreenLighting=" << (values.enbAmbient ? '1' : '0')
                << "\nEnbSkylightField=" << (values.enbSky ? '1' : '0')
                << "\nEnbIblTint=" << (values.enbIbl ? '1' : '0')
                << "\nEnbReflectionFilter=" << (values.enbFilter ? '1' : '0')
                << "\nNativeMeshLights=" << (values.expandedMeshLights ? '1' : '0')
                << "\nExteriorPbrFill=" << (values.exteriorFill ? '1' : '0')
                << "\nUpscaledMaterialAA=" << (values.exteriorAA ? '1' : '0')
                << "\nEnbDynamicCubemap=" << (values.enbCube ? '1' : '0')
                << "\nPreserveEnbShaders=" << (values.preserveEnbShaders ? '1' : '0')
                << "\nLamplighterMaterialRoute=" << (values.lamplighterMaterialRoute ? '1' : '0')
                << "\nSeparateVertexOcclusion=" << (values.separateVertexOcclusion ? '1' : '0') << '\n';
            return output.str();
        }

        using IniBlock = std::pair<std::string, std::size_t>;
        using IniFields = std::map<std::string, std::string>;
        struct IniKeyLine
        {
            std::size_t line, offset, size;
        };
        struct IniBlockLines
        {
            std::size_t end = 0;
            std::map<std::string, std::vector<IniKeyLine>> keys;
        };
        struct IniDocument
        {
            std::vector<std::string_view> lines;
            std::map<IniBlock, IniBlockLines> blocks;
            std::string_view newline = "\n";
        };

        IniDocument ScanIni(std::string_view contents)
        {
            IniDocument doc;
            std::optional<IniBlock> block;
            std::size_t material = 0, skyVolume = 0;
            while (!contents.empty()) {
                const auto end = contents.find('\n');
                const auto line = contents.substr(0, end == contents.npos ? end : end + 1);
                contents.remove_prefix(line.size());
                auto entry = Trim(line.ends_with('\n') ? line.substr(0, line.size() - 1) : line);
                if (doc.lines.empty() && entry.starts_with("\xef\xbb\xbf")) entry = Trim(entry.substr(3));
                if (doc.lines.empty() && line.ends_with("\r\n")) doc.newline = "\r\n";
                const auto index = doc.lines.size();
                doc.lines.push_back(line);
                if (const auto section = IniSection(entry); !section.empty()) {
                    if (block) doc.blocks[*block].end = index;
                    if (section == "Material" || section.starts_with("Material."))
                        block = IniBlock{"Material", ++material};
                    else if (section == "SkyVolume" || section.starts_with("SkyVolume."))
                        block = IniBlock{"SkyVolume", ++skyVolume};
                    else
                        block = IniBlock{std::string(section), 0};
                    doc.blocks.try_emplace(*block);
                    continue;
                }
                if (!block || entry.starts_with(';') || entry.starts_with('#')) continue;
                const auto equal = entry.find('=');
                if (equal == entry.npos) continue;
                const auto key = Trim(entry.substr(0, equal));
                if (key.empty()) continue;
                const auto value = entry.substr(equal + 1);
                const auto token = IniToken(value, IniPathKey(key));
                // Empty values carry no Trim() pointer. Insert before trailing
                // whitespace or the inline comment, leaving that text intact.
                const auto offset = token.empty() ? equal + 1 :
                    static_cast<std::size_t>(token.data() - entry.data());
                doc.blocks[*block].keys[std::string(key)].push_back(
                    {index, static_cast<std::size_t>(entry.data() - line.data()) + offset, token.size()});
            }
            if (block) doc.blocks[*block].end = doc.lines.size();
            return doc;
        }

        std::string_view IniLineValue(const IniDocument& doc, const IniKeyLine& line)
        {
            return doc.lines[line.line].substr(line.offset, line.size);
        }

        std::string MergeIni(const std::string& original, const Settings& before, const Settings& after)
        {
            const auto oldText = SerializeSettings(before);
            const auto newText = SerializeSettings(after);
            const auto old = ScanIni(oldText);
            const auto next = ScanIni(newText);
            const auto disk = ScanIni(original);
            std::map<std::size_t, std::pair<IniKeyLine, std::string>> replacements;
            std::map<std::size_t, std::string> insertions;
            auto add = [&](std::size_t at, std::string_view text) {
                auto& here = insertions[at];
                if (here.empty() && at > 0 && !disk.lines[at - 1].ends_with('\n')) here += disk.newline;
                here += text;
                here += disk.newline;
            };
            for (const auto& [name, block] : next.blocks) {
                const auto previous = old.blocks.find(name);
                const auto current = disk.blocks.find(name);
                IniFields changes;
                for (const auto& [key, rows] : block.keys) {
                    const auto value = IniLineValue(next, rows.back());
                    if (previous != old.blocks.end()) {
                        const auto oldValue = previous->second.keys.find(key);
                        if (oldValue != previous->second.keys.end() &&
                            IniLineValue(old, oldValue->second.back()) == value) continue;
                    }
                    changes.emplace(key, value);
                }
                if (previous != old.blocks.end()) {
                    // An absent canonical Material value means inheritance. Blank
                    // every duplicate, so a preceding explicit value can't win.
                    for (const auto& [key, rows] : previous->second.keys)
                        if (!block.keys.contains(key)) changes.emplace(key, "");
                }
                if (changes.empty()) continue;
                const auto at = current == disk.blocks.end() ? disk.lines.size() : current->second.end;
                if (current == disk.blocks.end()) {
                    const auto title = name.first + (name.second ? "." + std::to_string(name.second) : "");
                    add(at, '[' + title + ']');
                }
                for (const auto& [key, text] : changes) {
                    if (current != disk.blocks.end()) {
                        const auto row = current->second.keys.find(key);
                        if (row != current->second.keys.end()) {
                            // A blank inserted into an originally compact text
                            // comment would become ambiguous for a path value.
                            for (const auto& where : row->second) {
                                if (!text.empty() && where.line != row->second.back().line) continue;
                                auto replacement = text;
                                const auto suffix = disk.lines[where.line].substr(where.offset + where.size);
                                if (!text.empty() && !where.size && suffix.starts_with(';')) replacement += ' ';
                                replacements.insert_or_assign(where.line, std::pair{where, std::move(replacement)});
                            }
                            continue;
                        }
                    }
                    if (!text.empty()) add(at, key + '=' + text);
                }
            }
            std::string merged;
            for (std::size_t i = 0; i <= disk.lines.size(); ++i) {
                if (const auto insert = insertions.find(i); insert != insertions.end()) merged += insert->second;
                if (i == disk.lines.size()) break;
                const auto line = disk.lines[i];
                if (const auto replace = replacements.find(i); replace != replacements.end()) {
                    const auto& [where, value] = replace->second;
                    merged += line.substr(0, where.offset);
                    merged += value;
                    merged += line.substr(where.offset + where.size);
                } else {
                    merged += line;
                }
            }
            return merged;
        }

        std::optional<std::string> IniFileBytes()
        {
            std::ifstream input(iniPath, std::ios::binary);
            if (!input) return std::nullopt;
            std::string bytes;
            char buffer[4096];
            while (input.read(buffer, sizeof(buffer)) || input.gcount())
                bytes.append(buffer, static_cast<std::size_t>(input.gcount()));
            if (input.bad()) return std::nullopt;
            return bytes;
        }

        enum class IniSave { ok, ioError, changedOnDisk, structuralEdit };

        IniSave SaveSettings(const Settings& values)
        {
            const auto original = IniFileBytes();
            if (!original && GetFileAttributesA(iniPath) != INVALID_FILE_ATTRIBUTES) return IniSave::ioError;
            if (!original) {
                const auto error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND) return IniSave::ioError;
            }
            std::string output;
            if (original) {
                std::istringstream input(*original);
                const auto disk = ParseSettings(input);
                if (!disk || SerializeSettings(*disk) != SerializeSettings(savedSettings))
                    return IniSave::changedOnDisk;
                if (values.materials.size() < savedSettings.materials.size() ||
                    values.skyVolumes.size() != savedSettings.skyVolumes.size())
                    return IniSave::structuralEdit;
                output = MergeIni(*original, savedSettings, values);
                // Validate this exact edit before touching the original. Reject
                // ambiguous syntax or keys that fail to reproduce menu settings.
                std::istringstream check(output);
                const auto confirmed = ParseSettings(check);
                if (!confirmed || SerializeSettings(*confirmed) != SerializeSettings(values))
                    return IniSave::structuralEdit;
                if (output == *original) return IniSave::ok;
            } else {
                output = SerializeSettings(values);
            }
            const auto temp = std::string(iniPath) + ".tmp-" + std::to_string(GetCurrentProcessId()) +
                '-' + std::to_string(GetTickCount64());
            const auto file = CreateFileA(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return IniSave::ioError;
            bool written = true;
            std::string_view remaining(output);
            while (!remaining.empty()) {
                DWORD bytes = 0;
                const auto requested = static_cast<DWORD>(std::min<std::size_t>(remaining.size(), 65536));
                if (!WriteFile(file, remaining.data(), requested, &bytes, nullptr) || !bytes) {
                    written = false;
                    break;
                }
                remaining.remove_prefix(bytes);
            }
            if (written) written = FlushFileBuffers(file) != FALSE;
            if (!CloseHandle(file)) written = false;
            if (written) {
                // Compare once more just before atomic replacement; don't
                // discard edits made in an external editor while writing.
                if (IniFileBytes() != original) {
                    DeleteFileA(temp.c_str());
                    return IniSave::changedOnDisk;
                }
                const auto flags = MOVEFILE_WRITE_THROUGH | (original ? MOVEFILE_REPLACE_EXISTING : 0);
                if (MoveFileExA(temp.c_str(), iniPath, flags)) return IniSave::ok;
            }
            DeleteFileA(temp.c_str());
            return IniSave::ioError;
        }

        float SmoothStep(float start, float end, float hour)
        {
            const auto x = std::clamp((hour - start) / (end - start), 0.f, 1.f);
            return x * x * (3.f - 2.f * x);
        }

        enum class SceneKind { unavailable, interior, exterior };

        struct SceneExposureTransition
        {
            SceneKind scene = SceneKind::unavailable;
            float displayed = 0.f;
            float start = 0.f;
            ULONGLONG startedAt = 0;
            bool active = false;

            float Update(SceneKind nextScene, float target, ULONGLONG now)
            {
                if (nextScene == SceneKind::unavailable)
                    return scene == SceneKind::unavailable ? target : displayed;

                if (scene != SceneKind::unavailable && nextScene != scene) {
                    start = displayed;
                    startedAt = now;
                    active = start != target;
                }
                scene = nextScene;
                constexpr ULONGLONG duration = 450;
                if (!active || now - startedAt >= duration) {
                    active = false;
                    return displayed = target;
                }

                const float weight = SmoothStep(0.f, float(duration), float(now - startedAt));
                // Quantize the blend weight so material state buffers can be reused.
                return displayed = std::lerp(start, target, std::round(weight * 64.f) / 64.f);
            }
        };

        struct Scene
        {
            float hour = 12.f;
            SceneKind kind = SceneKind::unavailable;
            std::uint32_t cellFormID = 0;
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
                kind, cell ? Field<std::uint32_t>(cell, 0x14) : 0u};
        }

        void SetSkyVolume(const Settings& configured, const Scene& scene, LightingValues& values,
            std::array<std::string_view, 4>& maps)
        {
            if (scene.kind != SceneKind::interior || !scene.cellFormID) return;
            unsigned count = 0;
            for (const auto& volume : configured.skyVolumes) {
                if (volume.cell != scene.cellFormID) continue;
                const auto& box = volume.bounds;
                if (box[0] >= box[3] || box[1] >= box[4] || box[2] >= box[5]) continue;
                const unsigned slot = 64 + 8 * count;
                std::copy_n(box.begin(), 3, values.begin() + slot);
                values[slot + 3] = 1.f;
                std::copy_n(box.begin() + 3, 4, values.begin() + slot + 4);
                maps[count] = volume.reflectionMap;
                if (++count == maps.size()) break;
            }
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

        struct ImFont;
        struct ImFontGlyph;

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
            // Optional cimgui exports (ImWchar16 in framework 3.14).
            ImFont* (*getFont)() = nullptr;
            const ImFontGlyph* (*findGlyphNoFallback)(ImFont*, std::uint16_t) = nullptr;
        } ui;

        void DrawMenuFontStatus()
        {
            if (!ui.getFont || !ui.findGlyphNoFallback) return;
            auto* font = ui.getFont();
            if (font && ui.findGlyphNoFallback(font, 0x5149) &&
                ui.findGlyphNoFallback(font, 0x8D28)) return; // 光 and 质
            ui.text("Chinese glyphs missing in the active SKSE Menu Framework font.", nullptr);
            ui.text("Use [Fonts] EnableChinese=true and a Chinese-capable PrimaryFont.", nullptr);
        }

        template<std::size_t N>
        void DrawSliders(const std::array<Control, N>& controls, std::array<float, N>& values, bool help,
            std::size_t first = 0, std::size_t last = N, std::bitset<N>* specified = nullptr,
            const std::array<float, N>* inherited = nullptr)
        {
            for (std::size_t index = first; index < last; ++index) {
                const auto& control = controls[index];
                ui.pushId(control.key);
                if (specified && !specified->test(index)) {
                    float display = (*inherited)[index];
                    if (ui.slider(control.label, &display, control.minimum, control.maximum, "%.2f", 1 << 4)) {
                        values[index] = display;
                        specified->set(index);
                    }
                    ui.sameLine(0.f, -1.f);
                    if (ui.smallButton("设为覆盖")) {
                        values[index] = display;
                        specified->set(index);
                    }
                    if (help && control.help) ui.text(control.help, nullptr);
                    ui.popId();
                    continue;
                }
                ui.slider(control.label, &values[index], control.minimum, control.maximum, "%.2f", 1 << 4);
                if (!std::isfinite(values[index])) values[index] = control.initial;
                values[index] = std::clamp(values[index], control.minimum, control.maximum);
                ui.sameLine(0.f, -1.f);
                if (ui.smallButton(specified ? "恢复继承" : "重置")) {
                    values[index] = control.initial;
                    if (specified) specified->reset(index);
                }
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

        void DrawLightingSwitches(Settings& edited, bool help)
        {
            for (size_t i = 12; i < 15; ++i) {
                bool enabled = edited.surface[i] >= 0.5f;
                if (ui.checkbox(surfaceControls[i].label, &enabled))
                    edited.surface[i] = enabled ? 1.f : 0.f;
                if (help) ui.text(surfaceControls[i].help, nullptr);
            }
        }

        void ResetMaterialDiagnostics()
        {
            materialDebugView.store(0, std::memory_order_relaxed);
            const std::lock_guard lock(diagnostic.mutex);
            static_cast<MaterialDiagnosticSample&>(diagnostic) = {};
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
            DrawMenuFontStatus();
            const Scene scene = ReadScene();
            char sceneText[128]{};
            std::snprintf(sceneText, sizeof(sceneText), "游戏时间 %.2f h  |  %s",
                static_cast<double>(scene.hour), scene.kind == SceneKind::interior ? "室内" : scene.kind == SceneKind::exterior ? "户外" : "场景未就绪");
            ui.text(sceneText, nullptr);
            ui.checkbox("暂时切回基础 PBR (A/B)", &preview);
            static bool parameterHelp = false;
            ui.checkbox("显示参数说明", &parameterHelp);
            if (ui.header("金属反射与光照过渡", 1 << 5)) {
                DrawSliders(surfaceControls, edited.surface, parameterHelp, 15, 16);
                if (parameterHelp) {
                    ui.text("补偿仅作用于命名 PBR 材质的金属镜面。", nullptr);
                    ui.text("室内外切换时，曝光和环境反射约在 450 毫秒内过渡。", nullptr);
                }
            }
            if (ui.header("ENB 与 Lamplighter 兼容", 1 << 5)) {
                ui.checkbox("使用 ENB 动态立方图（已验证版本）", &edited.enbCube);
                ui.checkbox("跟随 ENB 适应亮度调整高光", &edited.enbExposure);
                ui.checkbox("按 ENB 间接光强度减少重复补光", &edited.enbIndirect);
                ui.checkbox("ENB 动态立方图 GGX 预过滤", &edited.enbGgx);
                ui.checkbox("扩展点光源高光展宽", &edited.enbLamp);
                ui.checkbox("金属暗部与织物间接光平衡", &edited.enbMaterials);
                ui.checkbox("ENB 屏幕间接光与遮蔽", &edited.enbAmbient);
                ui.checkbox("ENB 天空光遮蔽", &edited.enbSky);
                ui.checkbox("ENB IBL 环境色", &edited.enbIbl);
                ui.checkbox("平滑 ENB 粗糙表面反射", &edited.enbFilter);
                ui.checkbox("保留 ENB 着色器（重启生效）", &edited.preserveEnbShaders);
                const char* enbStatus = "本次启动的 ENB 状态尚未就绪。";
                switch (enbStartupMode.load(std::memory_order_relaxed)) {
                case EnbStartupMode::absent: enbStatus = "本次启动未检测到 ENB。"; break;
                case EnbStartupMode::immediate: enbStatus = "本次启动检测到 ENB，使用创建时替换。"; break;
                case EnbStartupMode::preserving: enbStatus = "本次启动保留 ENB 着色器，匹配材质在绘制时替换。"; break;
                default: break;
                }
                ui.text(enbStatus, nullptr);
                ui.checkbox("Lamplighter 材质分流", &edited.lamplighterMaterialRoute);
                const char* routeStatus = "尚未检测到 Lamplighter，保留原光照路径。";
                if (!edited.lamplighterMaterialRoute) routeStatus = "已关闭：符合条件的材质也不执行 Lamplighter 分流。";
                else switch (lamplighterRouteStatus.load(std::memory_order_relaxed)) {
                    case RouteStatus::unsupported: routeStatus = "检测到不支持的 Lamplighter 版本或冲突组件。"; break;
                    case RouteStatus::needsEnb: routeStatus = "未启用 ENB 延迟替换，分流不工作。"; break;
                    case RouteStatus::waiting: routeStatus = "已识别兼容环境，尚未观察到可用的着色器。"; break;
                    case RouteStatus::validated: routeStatus = "着色器已通过校验，等待匹配的 PBR 材质。"; break;
                    case RouteStatus::bound: routeStatus = "本次会话已成功分流过 PBR 材质。"; break;
                    default: break;
                }
                ui.text(routeStatus, nullptr);

                if (parameterHelp) {
                    ui.text("默认开启，下一次匹配材质绘制生效。1.2.0 使用固定签名，1.3.1 实验路径核对原始技法和实际绑定着色器。", nullptr);
                    ui.text("1.3.1 匹配已验证的着色器和光照缓冲时，PBR 会读取额外点光和阴影。", nullptr);
                    ui.text("要对比有无分流，请切换上方开关；基础 PBR 对照不是 Lamplighter 开关。", nullptr);
                    ui.text("保存设置才写入 INI；ENB 挂钩模式仍是启动设置。", nullptr);
                }
            }
            if (ui.header("动态反射与环境光", 1 << 5)) {
                ui.checkbox("启用动态环境探针", &edited.dynamicProbe);
                if (preview) ui.text("A/B 对照期间暂停探针采集和采样。", nullptr);
                else if (edited.dynamicProbe) ui.text("装备进入主场景后自动采集。", nullptr);
                if (edited.dynamicProbe) {
                    ui.checkbox("按摄像机位置重投影历史倒影", &edited.probeReprojection);
                    DrawSliders(probeControls, edited.probe, parameterHelp);
                }
            }
            for (std::size_t index = 0; index < sceneKeys.size(); ++index) {
                ui.pushId(sceneKeys[index]);
                if (ui.header(sceneTitles[index], index == 0 ? 1 << 5 : 0))
                    DrawSliders(sceneControls, edited.scene[index], parameterHelp);
                ui.popId();
            }
            if (ui.header("材质诊断", 0)) {
                constexpr const char* views[]{"正常画面", "底色", "金属度", "材质粗糙度", "贴图 AO", "直接高光", "环境反射",
                    "输出限幅", "正入射反射色（F0）", "有效标量漫反射 AO", "有效镜面 AO", "间接漫反射",
                    "过滤后粗糙度", "静态与场景回退反射", "动态探针反射贡献", "反射 mip（红 HDR／绿 LDR／蓝探针）",
                    "限幅前线性亮度", "曝光后场景亮度", "限幅损失（红 漫反射／绿 最终）", "天空反射", "弯曲法线", "探针天空可见度",
                    "限幅前线性 RGB", "曝光和编码后的 RGB", "最终限幅损失 RGB", "顶点亮度原值", "实际顶点 AO 因子", "太阳方向微阴影系数",
                    "实际漫反射 AO（RGB）", "ENB 参数（红 AO／绿 IL／蓝暗适应）",
                    "ENB 状态（红天空光／绿 IBL／蓝 GGX）", "额外灯入射光", "屏幕响应（红 AO／绿 IL／蓝天空遮蔽）", "IBL 色调（中灰为中性）"};
                constexpr auto viewCount = static_cast<unsigned>(std::size(views));
                auto view = materialDebugView.load(std::memory_order_relaxed) % viewCount;
                const auto viewButton = [&](unsigned selected, bool sameLine = false) {
                    if (sameLine) ui.sameLine(0.f, -1.f);
                    if (ui.smallButton(views[selected])) view = selected;
                };
                ui.text("金属／粗糙：先核对遮罩，再看高光。", nullptr);
                viewButton(1);
                viewButton(2, true);
                viewButton(8, true);
                viewButton(3);
                viewButton(12, true);
                ui.text("发黑：先区分贴图 AO、实际遮蔽和缺少反射。", nullptr);
                viewButton(4);
                viewButton(9, true);
                viewButton(10, true);
                viewButton(28);
                viewButton(11);
                viewButton(13, true);
                ui.text("过亮：分清直接高光、环境反射和限幅。", nullptr);
                viewButton(5);
                viewButton(6, true);
                viewButton(7, true);
                viewButton(29);
                viewButton(30);
                viewButton(31);
                viewButton(32);
                viewButton(33);
                if (parameterHelp) {
                    ui.text("灰度图：金属度越白越接近金属；粗糙度越白越粗；AO 越白遮蔽越少。", nullptr);
                    ui.text("金属发黑且环境反射图也暗：先查立方图／探针和反射倍率，不要先提亮底色。", nullptr);
                    ui.text("高光像塑料：对照原始和过滤后粗糙度；若只有直射异常，先查光源，再检查 F0、清漆与水膜。", nullptr);
                }
                if (ui.smallButton("下一张诊断图")) view = (view + 1) % viewCount;
                ui.sameLine(0.f, -1.f);
                if (ui.smallButton("恢复正常画面")) view = 0;
                materialDebugView.store(view, std::memory_order_relaxed);
                char viewStatus[144]{};
                std::snprintf(viewStatus, sizeof(viewStatus), "所选视图 %u/%u：%s", view, viewCount - 1, views[view]);
                ui.text(viewStatus, nullptr);
                if (preview) ui.text("基础 PBR A/B 已开启，诊断图暂不显示。", nullptr);
                ui.text("诊断不会写入 INI。折叠此区会恢复正常画面。", nullptr);
                bool enabled = diagnostic.enabled.load(std::memory_order_relaxed);
                const bool toggled = ui.checkbox("记录匹配的环境或毛发材质", &enabled);
                static std::uint32_t lastCell{};
                static SceneKind lastScene = SceneKind::unavailable;
                const bool sceneChanged = lastCell != scene.cellFormID || lastScene != scene.kind;
                lastCell = scene.cellFormID;
                lastScene = scene.kind;
                if (toggled || sceneChanged) {
                    const std::lock_guard lock(diagnostic.mutex);
                    static_cast<MaterialDiagnosticSample&>(diagnostic) = {};
                    diagnostic.enabled.store(enabled, std::memory_order_relaxed);
                }
                if (enabled) {
                    std::array<char, 256> filter;
                    {
                        const std::lock_guard lock(diagnostic.mutex);
                        filter = diagnostic.filter;
                    }
                    const bool changed = ui.input("遮罩或底色路径筛选", filter.data(), filter.size(), 0, nullptr, nullptr);
                    MaterialDiagnosticSample sample;
                    {
                        const std::lock_guard lock(diagnostic.mutex);
                        if (changed) {
                            diagnostic.filter = filter;
                            static_cast<MaterialDiagnosticSample&>(diagnostic) = {};
                        }
                        sample = diagnostic;
                    }
                    if (DiagnosticIsFresh(sample, GetTickCount64())) {
                        char summary[192]{};
                        std::snprintf(summary, sizeof(summary), "%s | 技术 %08x | 原始反射倍率 %.2f | 探针权重 %.2f",
                            sample.state, sample.technique, static_cast<double>(sample.scale),
                            static_cast<double>(sample.probeWeight));
                        ui.text(summary, nullptr);
                        if (const auto& pbr = sample.pbr) {
                            std::snprintf(summary, sizeof(summary), "材质倍率 %.2f | %s %.2f",
                                static_cast<double>(pbr->materialScale),
                                pbr->overrideScale ? "绝对倍率覆盖" : "继承材质倍率",
                                static_cast<double>(pbr->resolvedScale));
                            ui.text(summary, nullptr);
                            constexpr const char* effects[]{"绒毛", "微闪", "清漆", "薄片／次表面散射"};
                            for (unsigned i = 0; i < std::size(effects); ++i) {
                                const auto bit = 1u << i;
                                if ((pbr->inheritedEffects & bit) == 0 && (pbr->overriddenEffects & bit) == 0) continue;
                                std::snprintf(summary, sizeof(summary), "%s %s", effects[i],
                                    (pbr->overriddenEffects & bit) != 0 ? "使用显式设置" : "由遮罩名称启用");
                                ui.text(summary, nullptr);
                            }
                            if (!pbr->roomRequested) ui.text("当前绘制未请求房间反射贴图", nullptr);
                            for (unsigned slot = 0; slot < 4; ++slot) {
                                const unsigned bit = 1u << slot;
                                if (!(pbr->roomRequested & bit)) continue;
                                std::snprintf(summary, sizeof(summary), "房间探针 %u：%s", slot + 1,
                                    (pbr->roomBound & bit) ? "已绑定 HDR 立方体贴图" : "贴图未就绪或格式不符，使用回退反射");
                                ui.text(summary, nullptr);
                            }
                            if ((pbr->missingMaps & 1u) != 0) ui.text("绒毛贴图未绑定，使用底色", nullptr);
                            if ((pbr->missingMaps & 2u) != 0) ui.text("清漆颜色图未绑定，使用设置颜色", nullptr);
                            if ((pbr->missingMaps & 4u) != 0) ui.text("清漆法线图未绑定，使用基底法线", nullptr);
                            if ((pbr->missingMaps & 8u) != 0) ui.text("弯曲法线图未绑定，使用标量镜面遮蔽", nullptr);
                            if (!pbr->overrideScale && pbr->materialScale <= 0.f)
                                ui.text("材质倍率为零。核对资产后，可在多材质覆盖中手动设置绝对反射倍率。", nullptr);
                            std::snprintf(summary, sizeof(summary), "底色输入 %s | 场景输出 %s",
                                pbr->baseDecode, pbr->sceneEncoded ? "场景编码" : "线性");
                            ui.text(summary, nullptr);
                        }
                        if (*sample.reflection) ui.text(sample.reflection, nullptr);
                        if (*sample.emission) ui.text(sample.emission, nullptr);
                        ui.text(sample.mask.data(), nullptr);
                        ui.text(sample.base.data(), nullptr);
                        if (*sample.environment.data()) ui.text(sample.environment.data(), nullptr);
                    } else {
                        ui.text("当前没有新的匹配绘制记录。", nullptr);
                    }
                }
            } else {
                materialDebugView.store(0, std::memory_order_relaxed);
                if (diagnostic.enabled.exchange(false, std::memory_order_relaxed)) {
                    const std::lock_guard lock(diagnostic.mutex);
                    static_cast<MaterialDiagnosticSample&>(diagnostic) = {};
                }
            }
            if (ui.header("兼容性与色彩输出", 0)) {
                ui.checkbox("自动启用材质效果", &edited.automaticEffects);
                ui.checkbox("将顶点暗部仅用于间接遮蔽", &edited.separateVertexOcclusion);
                ui.checkbox("对线性视图中的 sRGB 底色使用着色器解码", &edited.forceManualBaseSrgb);
                if (parameterHelp) ui.text("用于 ENB 色彩对照。关闭时优先由硬件在过滤前解码。", nullptr);
                constexpr const char* modes[]{"自动（沿用原版规则）", "强制线性", "强制场景编码"};
                ui.text(modes[edited.sceneOutput], nullptr);
                if (ui.smallButton("切换场景输出模式")) edited.sceneOutput = (edited.sceneOutput + 1) % 3;
                if (parameterHelp) ui.text("保持自动可沿用原来的 ENB 行为。固定输出模式供同场景对照。", nullptr);
            }
            if (ui.header("材质与光源", 0)) {
                DrawSliders(surfaceControls, edited.surface, parameterHelp, 0, 12);
                DrawLightingSwitches(edited, parameterHelp);
            }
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
                if (edited.materials.size() < savedSettings.materials.size()) {
                    ui.text("已移除的磁盘覆盖项仅对本次游戏生效。无损保存不能删除旧段；如需永久移除，请先备份 INI，再手动删除对应段。", nullptr);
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
                    DrawPath("底色路径（用于区分共用遮罩）", material.baseTexture);
                    auto inherited = MaterialParameters(Trim(material.mask.data()), edited.automaticEffects);
                    if (const auto* preset = FindImportedMaterial(edited, material.mask.data(), material.baseTexture.data())) {
                        for (std::size_t i = 0; i < inherited.size(); ++i)
                            if (preset->specified.test(i)) inherited[i] = preset->values[i];
                    }
                    const auto drawMaterialSliders = [&](std::size_t first, std::size_t last = materialControls.size()) {
                        DrawSliders(materialControls, material.values, parameterHelp, first, last, &material.specified, &inherited);
                    };
                    if (ui.header("独立自发光", 0)) {
                        DrawPath("自发光贴图覆盖（留空读取 NIF）", material.emissiveMap);
                        drawMaterialSliders(21, 22);
                    }
                    if (parameterHelp) ui.text("Data 相对路径优先。仅填写文件名时可匹配不同目录的同名遮罩。", nullptr);
                    drawMaterialSliders(0, 3);
                    drawMaterialSliders(24, 25);
                    if (ui.header("PBR 参数、天空与水膜", 0)) {
                        DrawPath("线性弯曲法线图", material.bentNormalMap);
                        DrawPath("预滤波天空立方图", material.skyMap);
                        drawMaterialSliders(25, 43);
                        drawMaterialSliders(45, 46);
                    }
                    if (ui.header("材质发黑与过亮：间接光校准", 0)) {
                        ui.text("先核对贴图与反射来源，再调倍率；底色和直射不会随这两项改变。", nullptr);
                        drawMaterialSliders(43, 45);
                    }
                    if (ui.header("绒毛", 0)) {
                        DrawPath("绒毛贴图", material.fuzzMap);
                        drawMaterialSliders(3, 5);
                        drawMaterialSliders(12, 15);
                    }
                    if (ui.header("微闪与散射", 0)) {
                        drawMaterialSliders(5, 6);
                        drawMaterialSliders(9, 12);
                        drawMaterialSliders(15, 17);
                    }
                    if (ui.header("镜面与清漆", 0)) {
                        DrawPath("清漆颜色与覆盖图", material.coatColorMap);
                        DrawPath("清漆法线与粗糙度图", material.coatNormalMap);
                        drawMaterialSliders(6, 9);
                        drawMaterialSliders(17, 21);
                        drawMaterialSliders(22, 24);
                    }
                    ui.popId();
                }
            }
            if (ui.smallButton("恢复全部默认")) {
                auto importedMaterials = std::move(edited.importedMaterials);
                edited = {};
                edited.importedMaterials = std::move(importedMaterials);
                materialIndex = 0;
                ++materialEditorGeneration;
                preview = false;
                ResetMaterialDiagnostics();
                saveStatus = "已恢复默认值，已退出对照和诊断画面。未写入 INI。";
            }
            ui.sameLine(0.f, -1.f);
            if (ui.smallButton("读取已保存设置")) {
                if (auto loaded = ReadSettings()) {
                    savedSettings = edited = std::move(*loaded);
                    materialIndex = 0;
                    ++materialEditorGeneration;
                    preview = false;
                    ResetMaterialDiagnostics();
                    saveStatus = "已读取磁盘设置，已退出对照和诊断画面。";
                } else {
                    saveStatus = "读取失败。当前设置已保留。";
                }
            }
            ui.sameLine(0.f, -1.f);
            if (ui.smallButton("保存设置")) {
                const auto saved = SaveSettings(edited);
                if (saved == IniSave::ok) {
                    savedSettings = edited;
                    saveStatus = "已保存 NativePBR.ini。";
                } else if (saved == IniSave::changedOnDisk) {
                    saveStatus = "磁盘上的 NativePBR.ini 已更改。请重新载入后再保存。";
                } else if (saved == IniSave::structuralEdit) {
                    saveStatus = "无法无损保存这项结构更改。原 INI 未修改，请先备份，再用文本编辑器调整。";
                } else {
                    saveStatus = "保存失败，请检查 MO2 输出目录。";
                }
            }
            if (edited != savedSettings) ui.text("有未保存的设置", nullptr);
            if (*saveStatus) ui.text(saveStatus, nullptr);
            {
                const std::lock_guard lock(settingsMutex);
                // The route switch is read separately in the draw gate. Changing only it must not
                // invalidate the expensive per-thread lighting/material snapshots.
                const bool wantedRoute = edited.lamplighterMaterialRoute;
                const bool oldRoute = settings.lamplighterMaterialRoute;
                edited.lamplighterMaterialRoute = oldRoute;
                const bool refreshSnapshots = settings != edited || bypass.load(std::memory_order_relaxed) != preview;
                edited.lamplighterMaterialRoute = wantedRoute;
                if (refreshSnapshots) {
                    settings = std::move(edited);
                    bypass.store(preview, std::memory_order_relaxed);
                    probeTransitionMs.store(static_cast<unsigned>(settings.probe[2] * 1000.f + 0.5f), std::memory_order_relaxed);
                    probeCaptureMs.store(static_cast<unsigned>(settings.probe[3] * 1000.f + 0.5f), std::memory_order_relaxed);
                    probeReprojectionEnabled.store(settings.probeReprojection, std::memory_order_relaxed);
                    sceneOutputPolicy.store(settings.sceneOutput, std::memory_order_relaxed);
                    forceManualBaseSrgb.store(settings.forceManualBaseSrgb, std::memory_order_relaxed);
                    separateVertexOcclusion.store(settings.separateVertexOcclusion, std::memory_order_relaxed);

                    probeRequested.store(settings.dynamicProbe && !preview, std::memory_order_relaxed);
                    settingsRevision.fetch_add(1, std::memory_order_release);
                } else if (oldRoute != wantedRoute) {
                    settings.lamplighterMaterialRoute = wantedRoute;
                }
                if (oldRoute != wantedRoute) {
                    lamplighterRouteEnabled.store(wantedRoute, std::memory_order_relaxed);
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
        probeCaptureMs.store(static_cast<unsigned>(settings.probe[3] * 1000.f + 0.5f), std::memory_order_relaxed);
        probeReprojectionEnabled.store(settings.probeReprojection, std::memory_order_relaxed);
        sceneOutputPolicy.store(settings.sceneOutput, std::memory_order_relaxed);
        forceManualBaseSrgb.store(settings.forceManualBaseSrgb, std::memory_order_relaxed);
        separateVertexOcclusion.store(settings.separateVertexOcclusion, std::memory_order_relaxed);
        lamplighterRouteEnabled.store(settings.lamplighterMaterialRoute, std::memory_order_relaxed);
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

    unsigned ProbeCaptureMilliseconds()
    {
        return probeCaptureMs.load(std::memory_order_relaxed);
    }

    bool ProbeReprojectionEnabled()
    {
        return probeReprojectionEnabled.load(std::memory_order_relaxed);
    }

    unsigned SceneOutputPolicy()
    {
        return sceneOutputPolicy.load(std::memory_order_relaxed);
    }

    bool ForceManualBaseSrgb()
    {
        return forceManualBaseSrgb.load(std::memory_order_relaxed) && !MaterialPreviewBypassed();
    }

    void SetLamplighterRouteStatus(RouteStatus status)
    {
        const auto current = lamplighterRouteStatus.load(std::memory_order_relaxed);
        if (status == RouteStatus::validated && current == RouteStatus::bound) return;
        if (status == RouteStatus::validated) {
            auto expected = RouteStatus::waiting;
            lamplighterRouteStatus.compare_exchange_strong(expected, status, std::memory_order_relaxed);
        } else lamplighterRouteStatus.store(status, std::memory_order_relaxed);
    }

    bool LamplighterMaterialRouteEnabled()
    {
        return lamplighterRouteEnabled.load(std::memory_order_relaxed);
    }

    void SetEnbStartupMode(bool detected, bool preserving)
    {
        enbStartupMode.store(!detected ? EnbStartupMode::absent :
            preserving ? EnbStartupMode::preserving : EnbStartupMode::immediate, std::memory_order_relaxed);
    }

    bool PreserveEnbShaders()
    {
        const std::lock_guard lock(settingsMutex);
        return settings.preserveEnbShaders;
    }

    bool SeparateVertexOcclusion()
    {
        return separateVertexOcclusion.load(std::memory_order_relaxed) && !MaterialPreviewBypassed();
    }

    unsigned MaterialDebugView()
    {
        return MaterialPreviewBypassed() ? 0u : materialDebugView.load(std::memory_order_relaxed);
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
        Load(module, "igGetFont", ui.getFont);
        Load(module, "ImFont_FindGlyphNoFallback", ui.findGlyphNoFallback);
        writeLog = log;
        registered = true;
        // This entry must remain readable so users can find font diagnostics.
        addItem("NativePBR/Lighting 光照与材质", RenderMenu);
        log("NativePBR: registered Lighting menu with SKSE Menu Framework.\n");
    }

    void ObserveMaterialDiagnostic(std::string_view mask, std::string_view base, std::string_view environment,
        unsigned technique, const char* state, float scale, float probeWeight, const char* reflection,
        const char* emission, const PbrDrawDiagnostic* pbr)
    {
        if (!diagnostic.enabled.load(std::memory_order_relaxed)) return;
        const auto now = GetTickCount64();
        const std::lock_guard lock(diagnostic.mutex);
        if (!diagnostic.enabled.load(std::memory_order_relaxed)) return;
        if (diagnostic.lastUpdate && now - diagnostic.lastUpdate < 200) return;
        const auto filter = Trim(diagnostic.filter.data());
        if (!filter.empty()) {
            const auto matches = [&](std::string_view path) {
                return std::search(path.begin(), path.end(), filter.begin(), filter.end(),
                    [](char a, char b) { return _strnicmp(&a, &b, 1) == 0; }) != path.end();
            };
            if (!matches(mask) && !matches(base)) return;
        }
        const auto copy = [](auto& out, std::string_view in) {
            const auto count = std::min(in.size(), out.size() - 1);
            if (count) std::copy_n(in.begin(), count, out.begin());
            out[count] = '\0';
        };
        copy(diagnostic.mask, mask);
        copy(diagnostic.base, base);
        copy(diagnostic.environment, environment);
        diagnostic.lastUpdate = now;
        diagnostic.state = state;
        diagnostic.reflection = reflection;
        diagnostic.emission = emission;
        diagnostic.technique = technique;
        diagnostic.scale = scale;
        diagnostic.probeWeight = probeWeight;
        diagnostic.pbr = pbr ? std::optional{*pbr} : std::nullopt;
    }

    bool HasLightingAdjustment(const LightingValues& values, bool includeSurfaceLayers)
    {
        const auto end = values.begin() + (includeSurfaceLayers ? 40 : 10);
        return !std::equal(values.begin(), end, neutral.begin());
    }

    static LightingValues ResolveMaterialLighting(const Settings& configured, bool preview, LightingValues result,
        std::string_view maskPath, MaterialMaps* maps, std::string_view baseTexture, NifLayerPaths nifLayers = {})
    {
        if (maps) {
            *maps = {};
            maps->useNifEmissive = !preview && configured.automaticEffects;
        }
        const auto* material = preview ? nullptr : FindMaterial(configured.materials, maskPath, baseTexture);
        const auto* imported = preview ? nullptr : FindImportedMaterial(configured, maskPath, baseTexture);
        auto parameters = MaterialParameters(maskPath, !preview && configured.automaticEffects);
        if (maps && maps->useNifEmissive) {
            const auto derive = [&](size_t index) {
                return parameters[index] == 0.f && !(material && material->specified.test(index)) &&
                    !(imported && imported->specified.test(index));
            };
            maps->deriveFuzzWeight = !nifLayers.fuzz.empty() && derive(3);
            maps->deriveCoatWeight = (!nifLayers.coatColor.empty() || !nifLayers.coatNormal.empty()) && derive(7);
            if (maps->deriveFuzzWeight) parameters[3] = 0.35f;
            if (maps->deriveCoatWeight) parameters[7] = 0.35f;
        }
        if (imported) {
            for (std::size_t i = 0; i < parameters.size(); ++i)
                if (imported->specified.test(i)) parameters[i] = imported->values[i];
        }
        if (maps) {
            constexpr std::array<std::size_t, 5> weightIndices{3, 5, 7, 15, 16};
            for (unsigned i = 0; i < weightIndices.size(); ++i) {
                const auto bit = 1u << std::min(i, 3u);
                if (material && material->specified.test(weightIndices[i])) maps->overriddenEffects |= bit;
                else if (parameters[weightIndices[i]] != 0.f) maps->inheritedEffects |= bit;
            }
        }
        if (material) {
            for (std::size_t i = 0; i < parameters.size(); ++i)
                if (material->specified.test(i)) parameters[i] = material->values[i];
        }
        result[0] = std::clamp(result[0] + parameters[0], -2.f, 2.f);
        result[1] = std::min(3.f, result[1] * parameters[1]);
        result[4] = std::clamp(result[4] + parameters[2], -0.35f, 0.35f);
        result[12] = parameters[3];
        result[13] = parameters[5];
        result[17] = parameters[6];
        result[18] = parameters[7];
        result[26] = parameters[15] > 0.f ? parameters[15] : -parameters[16];
        result[38] = parameters[22];
        if (parameters[23] >= 0.f) result[39] = 1.f + parameters[23];
        if (parameters[24] >= 0.f) result[41] = parameters[24];
        result[44] = parameters[25] >= 0.5f ? 1.f : 0.f;
        result[45] = parameters[26] - 1.f;
        result[46] = parameters[27] - 1.f;
        result[48] = parameters[28] < 0.f ? 0.f : 1.f + parameters[28];
        result[49] = parameters[29] >= 0.5f ? 1.f : 0.f;
        const bool exteriorSky = result[53] > 0.f;
        result[53] = exteriorSky ? parameters[30] : 0.f;
        result[62] = exteriorSky || result[67] > 0.f ? parameters[41] : 0.f;
        result[63] = result[67] > 0.f ? parameters[42] : 0.f;
        result[54] = parameters[31];
        result[56] = parameters[32];
        result[57] = parameters[33];
        result[58] = std::round(parameters[34]);
        result[59] = parameters[35] - 1.f;
        if (maps) maps->authoredMipCurve = (material && material->specified.test(35)) ||
            (imported && imported->specified.test(35));
        result[55] = std::round(parameters[36]);
        result[51] = parameters[37] < 0.f ? 0.f : 1.f + parameters[37];
        result[60] = parameters[38];
        result[61] = parameters[40] >= 0.5f ? 1.f : 0.f;
        if (parameters[39] >= 0.f) result[43] = parameters[39];
        result[100] = parameters[43];
        result[101] = parameters[44];
        result[102] = parameters[45] >= 0.5f ? 1.f : 0.f;
        if (maps) {
            const auto resolveMap = [material, imported](auto member) {
                if (material) {
                    const auto value = Trim((material->*member).data());
                    if (!value.empty()) return value;
                }
                return imported ? Trim((imported->*member).data()) : std::string_view{};
            };
            maps->bentNormal = resolveMap(&MaterialSettings::bentNormalMap);
            maps->sky = resolveMap(&MaterialSettings::skyMap);
            maps->emissive = resolveMap(&MaterialSettings::emissiveMap);
            maps->emissiveStrength = parameters[21];
            if (result[12] > 0.f) maps->fuzz = resolveMap(&MaterialSettings::fuzzMap);
            if (result[18] > 0.f) {
                maps->coatColor = resolveMap(&MaterialSettings::coatColorMap);
                maps->coatNormal = resolveMap(&MaterialSettings::coatNormalMap);
            }
            if (maps->useNifEmissive) {
                if (maps->bentNormal.empty()) maps->bentNormal = nifLayers.bentNormal;
                if (result[12] > 0.f && maps->fuzz.empty()) maps->fuzz = nifLayers.fuzz;
                if (result[18] > 0.f && maps->coatColor.empty()) maps->coatColor = nifLayers.coatColor;
                if (result[18] > 0.f && maps->coatNormal.empty()) maps->coatNormal = nifLayers.coatNormal;
            }
        }
        if (result[18] > 0.f) {
            result[19] = parameters[8];
            std::copy_n(parameters.begin() + 17, 4, result.begin() + 32);
        }
        if (result[12] > 0.f) {
            result[14] = parameters[4];
            std::copy_n(parameters.begin() + 12, 3, result.begin() + 23);
        }
        if (result[13] > 0.f) std::copy_n(parameters.begin() + 9, 3, result.begin() + 20);
        return result;
    }

    LightingValues GetLightingValues(std::string_view maskPath, MaterialMaps* maps, std::string_view baseTexture, NifLayerPaths nifLayers)
    {
        struct Snapshot
        {
            Settings settings;
            LightingValues values = neutral;
            std::array<std::string_view, 4> roomReflection{};
            ULONGLONG expires = 0;
            ULONGLONG lastRefresh = 0;
            std::uint64_t revision = 0;
            float moisture = 0.f;
            unsigned daylight{};
            std::array<SceneExposureTransition, 3> sceneTransitions;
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
            snapshot.roomReflection = {};
            snapshot.daylight = 0;
            if (!snapshot.bypass) {
                const auto scene = ReadScene();
                snapshot.values[53] = scene.kind == SceneKind::exterior ? 1.f : 0.f;
                SetSkyVolume(snapshot.settings, scene, snapshot.values, snapshot.roomReflection);
                const auto& day = snapshot.settings.scene[0];
                const auto& night = snapshot.settings.scene[1];
                if (scene.kind == SceneKind::interior) {
                    const auto& interior = snapshot.settings.scene[2];
                    std::copy_n(interior.begin(), 3, snapshot.values.begin());
                    snapshot.values[15] = interior[3];
                } else if (scene.kind == SceneKind::exterior) {
                    const float weight = SmoothStep(5.f, 8.f, scene.hour) * (1.f - SmoothStep(17.f, 20.f, scene.hour));
                    const float step = std::round(weight * 128.f) / 128.f;
                    if (snapshot.settings.exteriorFill && std::isfinite(step))
                        snapshot.daylight = static_cast<unsigned>(std::clamp(step,0.f,1.f)*255.f+0.5f);
                    for (std::size_t index = 0; index < 3; ++index)
                        snapshot.values[index] = std::lerp(night[index], day[index], step);
                    snapshot.values[15] = std::lerp(night[3], day[3], step);
                }
                for (std::size_t index = 0; index < snapshot.sceneTransitions.size(); ++index)
                    snapshot.values[index] = snapshot.sceneTransitions[index].Update(scene.kind, snapshot.values[index], now);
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
                std::copy_n(snapshot.settings.surface.begin() + 8, 4, snapshot.values.begin() + 40);
                snapshot.values[96] = snapshot.settings.surface[14] >= 0.5f ? 1.f : 0.f;
                snapshot.values[98] = snapshot.settings.surface[12] >= 0.5f ? 1.f : 0.f;
                snapshot.values[99] = snapshot.settings.surface[13] >= 0.5f ? 1.f : 0.f;
                snapshot.values[103] = snapshot.settings.surface[15];
            } else {
                snapshot.sceneTransitions = {};
            }
        }

        if (maskPath.empty() && !maps) return snapshot.values;
        auto result = ResolveMaterialLighting(snapshot.settings, snapshot.bypass, snapshot.values, maskPath, maps, baseTexture, nifLayers);
        if (maps) {
            maps->expandedMeshLights = snapshot.settings.expandedMeshLights && !snapshot.bypass;
            maps->daylight = snapshot.daylight;
            maps->exteriorAA = snapshot.settings.exteriorAA && snapshot.values[53] > 0.f;
            maps->enbCube = !snapshot.bypass && snapshot.settings.enbCube;
            maps->enbExposure = snapshot.settings.enbExposure;
            maps->enbIndirect = snapshot.settings.enbIndirect;
            maps->enbGgx = snapshot.settings.enbGgx;
            maps->enbLamp = snapshot.settings.enbLamp;
            maps->enbMaterials = snapshot.settings.enbMaterials;
            maps->enbAmbient = snapshot.settings.enbAmbient;
            maps->enbSky = snapshot.settings.enbSky;
            maps->enbIbl = snapshot.settings.enbIbl;
            maps->enbFilter = snapshot.settings.enbFilter;
            maps->roomReflection = snapshot.roomReflection;
        }
        return result;
    }
}

