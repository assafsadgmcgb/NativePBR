#include "../src/NifMaterialReload.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    std::string MaskLayout(std::string path)
    {
        std::transform(path.begin(), path.end(), path.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (path.ends_with("_height_mro.dds")) return "MRO + height";
        if (path.ends_with("_mro.dds")) return "MRO";
        if (path.ends_with("_orm.dds")) return "ORM";
        if (path.ends_with("_rmaos.dds")) return "RMAOS";
        return {};
    }

    std::string Utf8(const std::filesystem::path& path)
    {
        const auto text = path.u8string();
        return {text.begin(), text.end()};
    }

    std::filesystem::path WinningFile(const std::vector<std::filesystem::path>& roots, const std::filesystem::path& relative)
    {
        std::error_code error;
        for (const auto& root : roots)
            if (std::filesystem::is_regular_file(root / relative, error)) return root / relative;
        return {};
    }

    const char* DdsSpace(std::uint32_t dxgi)
    {
        switch (dxgi) {
        case 29: case 72: case 75: case 78: case 91: case 93: case 99: return "sRGB-tagged";
        case 2: case 6: case 10: case 16: case 26: case 95: case 96: return "linear float/HDR storage";
        default: return "not sRGB-tagged; author/slot decides";
        }
    }

    const char* DdsAlphaStorage(std::uint32_t dxgi, const std::array<std::uint32_t, 32>& header)
    {
        switch (dxgi) {
        case 2: case 10: case 11: case 24: case 28: case 29: case 74: case 75:
        case 77: case 78: case 87: case 91: case 98: case 99: return "multi-bit channel";
        case 71: case 72: return "BC1: no continuous channel";
        case 6: case 16: case 26: case 80: case 81: case 83: case 84:
        case 88: case 93: case 95: case 96: return "none";
        default:
            if (dxgi) return "unknown for format";
            switch (header[21]) {
            case 0x31545844: return "BC1: no continuous channel"; // DXT1
            case 0x32545844: case 0x33545844: case 0x34545844: case 0x35545844:
                return "multi-bit channel"; // DXT2-5
            case 0x31495441: case 0x32495441: case 0x55344342: case 0x53344342:
            case 0x55354342: case 0x53354342: return "none"; // ATI/BC4/BC5
            default: return header[26] != 0 ? "explicit alpha bit mask" : "unknown or absent";
            }
        }
    }

    const char* AuthoredAlphaHint(std::size_t slot, std::string_view layout, bool envTechnique)
    {
        if (slot == 0) return "A role: base opacity/alpha test depends on shape and material";
        if (slot == 1) return "A role: normal encoding/gloss is not proven by this header";
        if (slot == 2) return "A role: cubemap metadata does not establish the shader's use";
        if (slot == 4) return "A role: emissive interpretation is material-dependent";
        if (!envTechnique) return "A role: not a native Environment Map shape; suffix alone is insufficient";
        if (layout == "MRO + height") return "A role candidate: NativePBR parallax height; verify effective runtime slot";
        if (layout == "MRO" || layout == "ORM") return "A role candidate: unused by named non-height mask";
        if (layout == "RMAOS") return "A role ambiguous: native specular multiplier vs CS dielectric F0; inspect RmaosMode/override";
        return "A role ambiguous: legacy environment mask/packing; no layout inferred";
    }

    const char* InspectDdsHeader(const std::filesystem::path& path, bool expectsCube, bool materialReport,
        std::size_t slot, std::string_view layout, bool envTechnique)
    {
        std::ifstream file(path, std::ios::binary);
        std::array<std::uint32_t, 32> header{};
        if (!file.read(reinterpret_cast<char*>(header.data()), sizeof(header)) || header[0] != 0x20534444 ||
            header[1] != 124 || header[19] != 32 || header[3] == 0 || header[4] == 0)
            return "invalid or unreadable DDS header";
        bool cube = (header[28] & 0x200) != 0;
        std::array<std::uint32_t, 5> dx10{};
        if (header[21] == 0x30315844) {
            if (!file.read(reinterpret_cast<char*>(dx10.data()), sizeof(dx10)) || dx10[3] == 0)
                return "invalid DDS DX10 header";
            cube = (dx10[2] & 4) != 0;
        }
        if (materialReport) {
            constexpr const char* alphaModes[]{"unknown", "straight", "premultiplied", "opaque", "custom data"};
            const auto mode = dx10[4] & 7;
            const auto dxgi = dx10[0];
            std::cout << " [DDS " << header[4] << 'x' << header[3] << ", mip "
                      << std::max(1u, header[7]);
            if (dxgi) std::cout << ", DXGI " << dxgi << ", " << DdsSpace(dxgi);
            else {
                std::cout << ", legacy ";
                if (header[20] & 4) {
                    for (unsigned shift = 0; shift < 32; shift += 8) {
                        const auto c = static_cast<unsigned char>(header[21] >> shift);
                        std::cout << (c >= 0x20 && c <= 0x7e ? static_cast<char>(c) : '?');
                    }
                } else std::cout << header[22] << " bpp";
                std::cout << ", transfer not tagged";
            }
            std::cout << ", alpha storage: " << DdsAlphaStorage(dxgi, header)
                      << ", alpha declaration: " << (mode < std::size(alphaModes) ? alphaModes[mode] : "reserved") << ']';
            std::cout << " [" << AuthoredAlphaHint(slot, layout, envTechnique) << ']';
            if ((slot == 1 || slot == 3) && std::string_view(DdsSpace(dxgi)) == "sRGB-tagged")
                std::cout << " [warning: expected linear data, DDS requests sRGB]";
            if ((slot == 3 && layout == "RMAOS") || (slot == 3 && layout == "MRO + height")) {
                const std::string_view channel = DdsAlphaStorage(dxgi, header);
                if (mode == 3 || channel == "none" || channel == "BC1: no continuous channel")
                    std::cout << " [warning: no continuous authored A; verify material intent]";
            }
        }
        if (cube != expectsCube) return expectsCube ? "expected cubemap" : "unexpected cubemap";
        return nullptr;
    }
}

int wmain(int argc, wchar_t** argv)
{
    if (argc >= 2 && std::wstring_view(argv[1]) == L"--patch-mask") {
        if (argc < 6 || (argc - 4) % 2 != 0) {
            std::cerr << "Usage: NativePBR-Inspect.exe --patch-mask <input> <new-output> <block> <mask> [<block> <mask>...]\n";
            return 2;
        }
        std::vector<NativePbr::NifMaskOverride> edits;
        for (int index = 4; index < argc; index += 2) {
            const std::wstring_view number(argv[index]);
            if (number.empty() || number.size() > 10 ||
                !std::all_of(number.begin(), number.end(), [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; }))
                return 2;
            const auto block = std::wcstoull(argv[index], nullptr, 10);
            const std::filesystem::path mask(argv[index + 1]);
            const auto value = Utf8(mask);
            if (block > UINT32_MAX || MaskLayout(value).empty() || mask.has_root_path() ||
                std::any_of(mask.begin(), mask.end(), [](const auto& part) { return part == L".." || part == L"."; }))
                return 2;
            edits.push_back({static_cast<std::uint32_t>(block), value});
        }
        if (!NativePbr::PatchNifMasks(argv[2], argv[3], edits)) {
            std::cerr << "Cannot apply the mask overrides to the selected SE Environment Map shapes or create the output.\n";
            return 1;
        }
        return 0;
    }
    if (argc < 3) {
        std::cerr << "Usage: NativePBR-Inspect.exe <highest-priority root> [--roots <UTF-8 priority list>] [--material-report] <NIF> [NIF...]\n";
        return 2;
    }

    const std::filesystem::path data(argv[1]);
    std::error_code error;
    if (!std::filesystem::is_directory(data, error)) {
        std::cerr << "The supplied Data or mod directory is unavailable.\n";
        return 2;
    }

    std::vector roots{data};
    int firstNif = 2;
    if (std::wstring_view(argv[2]) == L"--roots") {
        if (argc < 5) return 2;
        std::ifstream list{std::filesystem::path(argv[3])};
        if (!list) {
            std::cerr << "Cannot read the priority list.\n";
            return 2;
        }
        std::string root;
        bool first = true;
        while (std::getline(list, root)) {
            if (first && root.starts_with("\xef\xbb\xbf")) root.erase(0, 3);
            first = false;
            if (!root.empty())
                roots.emplace_back(std::u8string(root.begin(), root.end()));
        }
        firstNif = 4;
    }

    const bool materialReport = firstNif < argc && std::wstring_view(argv[firstNif]) == L"--material-report";
    if (materialReport) {
        ++firstNif;
        std::cout << "OFFLINE profile loose-file forecast; runtime-selected SRVs/overrides and BSA texture headers are not verified.\n";
    }
    if (firstNif >= argc) return 2;
    constexpr const char* slots[]{"base [0]", "normal [1]", "cube [4]", "mask [5]", "emissive [2]"};
    bool hadError = false;
    for (int index = firstNif; index < argc; ++index) {
        auto nif = std::filesystem::path(argv[index]);
        if (!nif.has_root_path() && (materialReport || !std::filesystem::is_regular_file(nif, error)))
            nif = WinningFile(roots, nif);
        const auto materials = NativePbr::InspectNifMaterials(nif.wstring());
        if (!materials) {
            std::cerr << "Cannot read a supported Skyrim SE NIF at argument " << index << ".\n";
            hadError = true;
            continue;
        }
        std::cout << "NIF " << Utf8(nif) << ", lighting shapes " << materials->size() << '\n';
        for (const auto& entry : *materials) {
            const auto& material = entry.material;
            const auto layout = MaskLayout(material.paths[3]);
            const char* description = !material.environmentMap ? "other lighting material" :
                layout.empty() ? "unnamed environment mask" : "NativePBR mask";
            std::cout << entry.blockIndex << "  " << entry.shape << "  " << description
                << "  " << layout << "  scale " << material.scale << '\n';
            for (std::size_t slot = 0; slot < std::size(slots); ++slot) {
                const auto& path = slot < material.paths.size() ? material.paths[slot] : material.emissivePath;
                if (path.empty()) continue;
                auto relative = std::filesystem::path(std::u8string(path.begin(), path.end()));
                if (relative.has_root_path() || std::any_of(relative.begin(), relative.end(),
                    [](const auto& component) { return component == L".."; })) {
                    std::cout << "  " << slots[slot] << "  " << path << "  [outside supplied root]\n";
                    continue;
                }
                auto part = relative.begin();
                if (part != relative.end() && _wcsicmp(part->c_str(), L"data") == 0) ++part;
                std::filesystem::path texture;
                if (part == relative.end() || _wcsicmp(part->c_str(), L"textures") != 0) texture = L"textures";
                for (; part != relative.end(); ++part) texture /= *part;
                const auto winner = WinningFile(roots, texture);
                std::cout << "  " << slots[slot] << "  " << path;
                if (winner.empty()) std::cout << "  [no loose match; check mounted archives]";
                else {
                    std::cout << "  [loose winner: " << Utf8(winner) << ']';
                    if (const auto problem = InspectDdsHeader(winner, slot == 2, materialReport, slot, layout, material.environmentMap))
                        std::cout << "  [" << problem << ']';
                    for (const auto& root : roots) {
                        const auto candidate = root / texture;
                        if (candidate != winner && std::filesystem::is_regular_file(candidate, error))
                            std::cout << "  [shadowed: " << Utf8(candidate) << ']';
                    }
                }
                std::cout << '\n';
            }
            if (material.environmentMap && !layout.empty() && material.scale <= 0.f)
                std::cout << "  Warning: NIF environment scale disables reflections.\n";
        }
    }
    return hadError ? 1 : 0;
}
