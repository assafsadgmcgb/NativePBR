#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "TextureReload.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <cstdio>

namespace NativePbr
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        using FileBytes = std::vector<unsigned char>;
        constexpr ULONGLONG pollMilliseconds = 500;
        constexpr ULONGLONG keepMilliseconds = 120'000;
        constexpr std::size_t maxFileSize = 512u * 1024u * 1024u;
        std::uintptr_t resourceGameBase = 0;

        constexpr std::uint32_t FourCC(char a, char b, char c, char d)
        {
            return std::uint32_t(a) | (std::uint32_t(b) << 8) |
                (std::uint32_t(c) << 16) | (std::uint32_t(d) << 24);
        }

        struct DdsPixelFormat
        {
            std::uint32_t size, flags, fourCC, bits, red, green, blue, alpha;
        };

        struct DdsHeader
        {
            std::uint32_t size, flags, height, width, pitch, depth, mipCount;
            std::uint32_t reserved[11];
            DdsPixelFormat pixel;
            std::uint32_t caps, caps2, caps3, caps4, reserved2;
        };

        struct DdsHeaderDx10
        {
            std::uint32_t format, dimension, miscFlags, arraySize, miscFlags2;
        };

        static_assert(sizeof(DdsHeader) == 124 && sizeof(DdsHeaderDx10) == 20);

        struct ColorFormats
        {
            DXGI_FORMAT typeless, linear, srgb;
        };

        constexpr ColorFormats colorFormats[] = {
            { DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB },
            { DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB },
            { DXGI_FORMAT_B8G8R8X8_TYPELESS, DXGI_FORMAT_B8G8R8X8_UNORM, DXGI_FORMAT_B8G8R8X8_UNORM_SRGB },
            { DXGI_FORMAT_BC1_TYPELESS, DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_BC1_UNORM_SRGB },
            { DXGI_FORMAT_BC2_TYPELESS, DXGI_FORMAT_BC2_UNORM, DXGI_FORMAT_BC2_UNORM_SRGB },
            { DXGI_FORMAT_BC3_TYPELESS, DXGI_FORMAT_BC3_UNORM, DXGI_FORMAT_BC3_UNORM_SRGB },
            { DXGI_FORMAT_BC7_TYPELESS, DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_BC7_UNORM_SRGB }
        };

        DXGI_FORMAT SelectFormat(DXGI_FORMAT file, DXGI_FORMAT original, TextureColorSpace intent)
        {
            for (const auto& family : colorFormats) {
                if (file != family.linear && file != family.srgb && file != family.typeless) continue;
                if (intent == TextureColorSpace::preserve) {
                    for (const auto& old : colorFormats) {
                        if (original == old.srgb) return family.srgb;
                        if (original == old.linear) return family.linear;
                    }
                    return file == family.srgb ? family.srgb : family.linear;
                }
                return intent == TextureColorSpace::srgb ? family.srgb : family.linear;
            }
            switch (file) {
            case DXGI_FORMAT_BC4_TYPELESS: return DXGI_FORMAT_BC4_UNORM;
            case DXGI_FORMAT_BC5_TYPELESS: return DXGI_FORMAT_BC5_UNORM;
            case DXGI_FORMAT_BC6H_TYPELESS: return DXGI_FORMAT_BC6H_UF16;
            case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
            default: return file;
            }
        }

        DXGI_FORMAT LegacyFormat(const DdsPixelFormat& p)
        {
            constexpr std::uint32_t fourCC = 0x4;
            constexpr std::uint32_t rgb = 0x40, luminance = 0x20000, alpha = 0x2, bump = 0x80000;
            if (p.flags & fourCC) {
                switch (p.fourCC) {
                case FourCC('D', 'X', 'T', '1'): return DXGI_FORMAT_BC1_UNORM;
                case FourCC('D', 'X', 'T', '2'):
                case FourCC('D', 'X', 'T', '3'): return DXGI_FORMAT_BC2_UNORM;
                case FourCC('D', 'X', 'T', '4'):
                case FourCC('D', 'X', 'T', '5'): return DXGI_FORMAT_BC3_UNORM;
                case FourCC('A', 'T', 'I', '1'):
                case FourCC('B', 'C', '4', 'U'): return DXGI_FORMAT_BC4_UNORM;
                case FourCC('B', 'C', '4', 'S'): return DXGI_FORMAT_BC4_SNORM;
                case FourCC('A', 'T', 'I', '2'):
                case FourCC('B', 'C', '5', 'U'): return DXGI_FORMAT_BC5_UNORM;
                case FourCC('B', 'C', '5', 'S'): return DXGI_FORMAT_BC5_SNORM;
                case 36: return DXGI_FORMAT_R16G16B16A16_UNORM;
                case 110: return DXGI_FORMAT_R16G16B16A16_SNORM;
                case 111: return DXGI_FORMAT_R16_FLOAT;
                case 112: return DXGI_FORMAT_R16G16_FLOAT;
                case 113: return DXGI_FORMAT_R16G16B16A16_FLOAT;
                case 114: return DXGI_FORMAT_R32_FLOAT;
                case 115: return DXGI_FORMAT_R32G32_FLOAT;
                case 116: return DXGI_FORMAT_R32G32B32A32_FLOAT;
                default: return DXGI_FORMAT_UNKNOWN;
                }
            }

            const auto masks = [&](std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a) {
                return p.red == r && p.green == g && p.blue == b && p.alpha == a;
            };
            if (p.flags & rgb) {
                if (p.bits == 32) {
                    if (masks(0xff, 0xff00, 0xff0000, 0xff000000)) return DXGI_FORMAT_R8G8B8A8_UNORM;
                    if (masks(0xff0000, 0xff00, 0xff, 0xff000000)) return DXGI_FORMAT_B8G8R8A8_UNORM;
                    if (masks(0xff0000, 0xff00, 0xff, 0)) return DXGI_FORMAT_B8G8R8X8_UNORM;
                    if (masks(0xffff, 0xffff0000, 0, 0)) return DXGI_FORMAT_R16G16_UNORM;
                }
                if (p.bits == 16) {
                    if (masks(0xf800, 0x7e0, 0x1f, 0)) return DXGI_FORMAT_B5G6R5_UNORM;
                    if (masks(0x7c00, 0x3e0, 0x1f, 0x8000)) return DXGI_FORMAT_B5G5R5A1_UNORM;
                    if (masks(0x0f00, 0x00f0, 0x000f, 0xf000)) return DXGI_FORMAT_B4G4R4A4_UNORM;
                }
            }
            if (p.flags & luminance) {
                if (p.bits == 8 && masks(0xff, 0, 0, 0)) return DXGI_FORMAT_R8_UNORM;
                if (p.bits == 16) {
                    if (masks(0xffff, 0, 0, 0)) return DXGI_FORMAT_R16_UNORM;
                    if (masks(0xff, 0, 0, 0xff00)) return DXGI_FORMAT_R8G8_UNORM;
                }
            }
            if ((p.flags & alpha) && p.bits == 8) return DXGI_FORMAT_A8_UNORM;
            if (p.flags & bump) {
                if (p.bits == 16 && masks(0xff, 0xff00, 0, 0)) return DXGI_FORMAT_R8G8_SNORM;
                if (p.bits == 32 && masks(0xff, 0xff00, 0xff0000, 0xff000000)) return DXGI_FORMAT_R8G8B8A8_SNORM;
                if (p.bits == 32 && masks(0xffff, 0xffff0000, 0, 0)) return DXGI_FORMAT_R16G16_SNORM;
            }
            return DXGI_FORMAT_UNKNOWN;
        }

        struct SurfaceLayout
        {
            std::size_t pitch, rows;
        };

        SurfaceLayout GetSurfaceLayout(DXGI_FORMAT format, std::size_t width, std::size_t height)
        {
            switch (format) {
            case DXGI_FORMAT_BC1_UNORM:
            case DXGI_FORMAT_BC1_UNORM_SRGB:
            case DXGI_FORMAT_BC4_UNORM:
            case DXGI_FORMAT_BC4_SNORM:
                return { ((width + 3) / 4) * 8, (height + 3) / 4 };
            case DXGI_FORMAT_BC2_UNORM:
            case DXGI_FORMAT_BC2_UNORM_SRGB:
            case DXGI_FORMAT_BC3_UNORM:
            case DXGI_FORMAT_BC3_UNORM_SRGB:
            case DXGI_FORMAT_BC5_UNORM:
            case DXGI_FORMAT_BC5_SNORM:
            case DXGI_FORMAT_BC6H_UF16:
            case DXGI_FORMAT_BC6H_SF16:
            case DXGI_FORMAT_BC7_UNORM:
            case DXGI_FORMAT_BC7_UNORM_SRGB:
                return { ((width + 3) / 4) * 16, (height + 3) / 4 };
            case DXGI_FORMAT_R32G32B32A32_FLOAT: return { width * 16, height };
            case DXGI_FORMAT_R32G32_FLOAT:
            case DXGI_FORMAT_R16G16B16A16_UNORM:
            case DXGI_FORMAT_R16G16B16A16_SNORM:
            case DXGI_FORMAT_R16G16B16A16_FLOAT: return { width * 8, height };
            case DXGI_FORMAT_R32_FLOAT:
            case DXGI_FORMAT_R10G10B10A2_UNORM:
            case DXGI_FORMAT_R11G11B10_FLOAT:
            case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
            case DXGI_FORMAT_R16G16_UNORM:
            case DXGI_FORMAT_R16G16_SNORM:
            case DXGI_FORMAT_R16G16_FLOAT:
            case DXGI_FORMAT_R8G8B8A8_UNORM:
            case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            case DXGI_FORMAT_R8G8B8A8_SNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM:
            case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            case DXGI_FORMAT_B8G8R8X8_UNORM:
            case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: return { width * 4, height };
            case DXGI_FORMAT_R16_FLOAT:
            case DXGI_FORMAT_R16_UNORM:
            case DXGI_FORMAT_R16_SNORM:
            case DXGI_FORMAT_R8G8_UNORM:
            case DXGI_FORMAT_R8G8_SNORM:
            case DXGI_FORMAT_B5G6R5_UNORM:
            case DXGI_FORMAT_B5G5R5A1_UNORM:
            case DXGI_FORMAT_B4G4R4A4_UNORM: return { width * 2, height };
            case DXGI_FORMAT_R8_UNORM:
            case DXGI_FORMAT_R8_SNORM:
            case DXGI_FORMAT_A8_UNORM: return { width, height };
            default: return {};
            }
        }

        ComPtr<ID3D11ShaderResourceView> CreateView(ID3D11Device* device, const FileBytes& bytes,
            DXGI_FORMAT originalFormat, TextureColorSpace colorSpace, bool wantCube)
        {
            std::size_t offset = sizeof(std::uint32_t) + sizeof(DdsHeader);
            if (bytes.size() < offset || std::memcmp(bytes.data(), "DDS ", 4) != 0) return {};

            DdsHeader header{};
            std::memcpy(&header, bytes.data() + sizeof(std::uint32_t), sizeof(header));
            if (header.size != sizeof(header) || header.pixel.size != sizeof(header.pixel) ||
                !header.width || !header.height || header.depth > 1 ||
                header.width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
                header.height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) return {};

            const auto mipCount = std::max(header.mipCount, 1u);
            UINT maxMips = 1;
            for (auto extent = std::max(header.width, header.height); extent > 1; extent >>= 1) ++maxMips;
            if (mipCount > maxMips) return {};

            constexpr std::uint32_t legacyCube = 0x200, allCubeFaces = 0xfc00, volume = 0x200000;
            if (header.caps2 & volume) return {};
            bool cube = (header.caps2 & legacyCube) != 0;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            if ((header.pixel.flags & 0x4) && header.pixel.fourCC == FourCC('D', 'X', '1', '0')) {
                DdsHeaderDx10 dx10{};
                if (bytes.size() - offset < sizeof(dx10)) return {};
                std::memcpy(&dx10, bytes.data() + offset, sizeof(dx10));
                offset += sizeof(dx10);
                if (dx10.dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D || dx10.arraySize != 1) return {};
                cube = (dx10.miscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) != 0;
                format = static_cast<DXGI_FORMAT>(dx10.format);
            } else {
                if (cube && (header.caps2 & allCubeFaces) != allCubeFaces) return {};
                format = LegacyFormat(header.pixel);
            }
            if (cube != wantCube || (cube && header.width != header.height)) return {};
            format = SelectFormat(format, originalFormat, colorSpace);

            constexpr unsigned cubeFaceCount = 6, maxTextureMips = 15;
            const UINT faces = cube ? cubeFaceCount : 1;
            std::array<D3D11_SUBRESOURCE_DATA, cubeFaceCount * maxTextureMips> data{};
            for (UINT face = 0; face < faces; ++face) {
                for (UINT mip = 0; mip < mipCount; ++mip) {
                    const auto [pitch, rows] = GetSurfaceLayout(format,
                        std::max(header.width >> mip, 1u), std::max(header.height >> mip, 1u));
                    const auto total = pitch * rows;
                    if (!total || total > bytes.size() - offset) return {};
                    data[face * mipCount + mip] = { bytes.data() + offset, UINT(pitch), UINT(total) };
                    offset += total;
                }
            }

            D3D11_TEXTURE2D_DESC texture{};
            texture.Width = header.width;
            texture.Height = header.height;
            texture.MipLevels = mipCount;
            texture.ArraySize = faces;
            texture.Format = format;
            texture.SampleDesc.Count = 1;
            texture.Usage = D3D11_USAGE_IMMUTABLE;
            texture.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            texture.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
            ComPtr<ID3D11Texture2D> resource;
            if (FAILED(device->CreateTexture2D(&texture, data.data(), &resource))) return {};

            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format = format;
            if (cube) {
                desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
                desc.TextureCube.MipLevels = mipCount;
            } else {
                desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                desc.Texture2D.MipLevels = mipCount;
            }
            ComPtr<ID3D11ShaderResourceView> view;
            if (FAILED(device->CreateShaderResourceView(resource.Get(), &desc, &view))) return {};
            return view;
        }

        std::wstring TexturePath(std::string_view input)
        {
            if (input.size() < 5 || input.size() > 2048) return {};
            std::string path(input);
            for (char& c : path) {
                if (c == '/') c = '\\';
                else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            }
            if (!path.ends_with(".dds") || path.front() == '\\' || path.find(':') != path.npos ||
                path.find('\0') != path.npos) return {};
            for (std::size_t pos = 0; pos < path.size();) {
                const auto end = path.find('\\', pos);
                const auto part = std::string_view(path).substr(pos, end - pos);
                if (part.empty() || part == "." || part.back() == '.' || part.back() == ' ') return {};
                if (end == path.npos) break;
                pos = end + 1;
            }
            if (!path.starts_with("data\\") && !path.starts_with("textures\\"))
                path.insert(0, "textures\\");
            if (!path.starts_with("data\\")) path.insert(0, "data\\");
            if (!path.starts_with("data\\textures\\")) return {};
            const auto inputSize = static_cast<int>(path.size());
            UINT page = CP_UTF8;
            DWORD flags = MB_ERR_INVALID_CHARS;
            int size = MultiByteToWideChar(page, flags, path.data(), inputSize, nullptr, 0);
            if (!size) {
                page = CP_ACP;
                flags = 0;
                size = MultiByteToWideChar(page, flags, path.data(), inputSize, nullptr, 0);
            }
            if (!size) return {};
            std::wstring result(size, L'\0');
            MultiByteToWideChar(page, flags, path.data(), inputSize, result.data(), size);
            return result;
        }

        ULONGLONG FileTime(FILETIME time)
        {
            return (ULONGLONG(time.dwHighDateTime) << 32) | time.dwLowDateTime;
        }

        struct Stamp
        {
            ULONGLONG modified, size, fileIndex;
            DWORD volume;
            bool operator==(const Stamp&) const = default;
        };

        Stamp GetStamp(const BY_HANDLE_FILE_INFORMATION& info)
        {
            return {FileTime(info.ftLastWriteTime), (ULONGLONG(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                (ULONGLONG(info.nFileIndexHigh) << 32) | info.nFileIndexLow, info.dwVolumeSerialNumber};
        }

        std::optional<Stamp> Stat(const std::wstring& path)
        {
            const auto file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return {};
            BY_HANDLE_FILE_INFORMATION info{};
            const bool ok = GetFileInformationByHandle(file, &info);
            CloseHandle(file);
            if (!ok || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
            return GetStamp(info);
        }

        std::shared_ptr<FileBytes> ReadFileContents(const std::wstring& path, const Stamp& stamp)
        {
            if (stamp.size > maxFileSize) return {};
            struct FileHandle
            {
                HANDLE handle;
                ~FileHandle() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
            };
            FileHandle input{ CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr) };
            BY_HANDLE_FILE_INFORMATION info{};
            if (input.handle == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(input.handle, &info) ||
                GetStamp(info) != stamp) return {};
            auto bytes = std::make_shared<FileBytes>(static_cast<std::size_t>(stamp.size));
            DWORD count = 0;
            if (!ReadFile(input.handle, bytes->data(), static_cast<DWORD>(bytes->size()), &count, nullptr) ||
                count != bytes->size() || Stat(path) != stamp) return {};
            return bytes;
        }

        std::shared_ptr<FileBytes> ReadMountedResource(const std::wstring& path)
        {
            // Skyrim SE 1.5.97 BSResourceNiBinaryStream. Let the engine resolve
            // the mounted archive and priority rather than guessing from names.
            constexpr std::uintptr_t openRva = 0xc76060;  // Address Library 69636
            constexpr std::uintptr_t closeRva = 0xc76340; // Address Library 69638
            if (!resourceGameBase || !path.starts_with(L"data\\") ||
                !std::all_of(path.begin(), path.end(), [](wchar_t c) { return c > 0 && c < 128; })) return {};
            std::string name;
            name.reserve(path.size() - 5);
            for (const auto c : std::wstring_view(path).substr(5)) name.push_back(static_cast<char>(c));
            using Read = std::uint32_t (*)(void*, void*, std::uint32_t, std::uint32_t*, std::uint32_t);
            struct Stream
            {
                void* table;
                std::uint32_t absolutePosition, padding;
                Read read;
                void* write;
                const void* resource;
                void* buffer;
                std::uint64_t positionAndError;
            };
            static_assert(sizeof(Stream) == 0x38 && offsetof(Stream, resource) == 0x20);
            using Open = Stream* (*)(Stream*, const char*, bool, void*);
            using Close = void (*)(Stream*);
            struct Resource
            {
                Stream stream{};
                Close close;
                ~Resource() { close(&stream); }
            } input{{}, reinterpret_cast<Close>(resourceGameBase + closeRva)};
            reinterpret_cast<Open>(resourceGameBase + openRva)(&input.stream, name.c_str(), false, nullptr);
            if (!input.stream.resource || !input.stream.read) return {};
            std::uint32_t size = 0;
            std::memcpy(&size, static_cast<const char*>(input.stream.resource) + 8, sizeof(size));
            constexpr std::uint32_t minimumDdsSize = sizeof(DdsHeader) + 4;
            if (size < minimumDdsSize || size > maxFileSize) return {};
            auto bytes = std::make_shared<FileBytes>(size);
            std::uint32_t component = 1;
            if (input.stream.read(&input.stream, bytes->data(), size, &component, 1) != size) return {};
            return bytes;
        }

        struct ViewKey
        {
            ID3D11Device* device;
            DXGI_FORMAT originalFormat;
            TextureColorSpace colorSpace;
            bool cube;
            MissingTexturePolicy missing;
            bool operator==(const ViewKey&) const = default;
        };

        struct TextureView
        {
            ViewKey key;
            std::uint64_t attempted = 0;
            ComPtr<ID3D11ShaderResourceView> current;
            bool resourceAttempted = false, fromResource = false;
            ULONGLONG lastUse{};
        };

        struct WatchedTexture
        {
            std::wstring path;
            ULONGLONG lastUse = 0;
            bool observed = false;
            bool requested = false;
            std::optional<Stamp> lastObserved;
            std::optional<Stamp> loaded;
            std::uint64_t revision = 0;
            ULONGLONG received{};
            std::shared_ptr<FileBytes> contents;
            std::vector<TextureView> views;
        };

        char PathCharacter(char value)
        {
            if (value == '/') return '\\';
            return value >= 'A' && value <= 'Z' ? static_cast<char>(value + 'a' - 'A') : value;
        }

        bool StartsPath(std::string_view path, std::string_view prefix)
        {
            return path.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), path.begin(),
                [](char left, char right) { return left == PathCharacter(right); });
        }

        struct PathHash
        {
            using is_transparent = void;
            std::size_t operator()(std::string_view value) const {
                std::size_t hash = 14695981039346656037ull;
                for (char c : value) {
                    hash ^= static_cast<unsigned char>(PathCharacter(c));
                    hash *= 1099511628211ull;
                }
                return hash;
            }
        };

        struct PathEqual
        {
            using is_transparent = void;
            bool operator()(std::string_view left, std::string_view right) const {
                return std::equal(left.begin(), left.end(), right.begin(), right.end(),
                    [](char a, char b) { return PathCharacter(a) == PathCharacter(b); });
            }
        };

        struct Cache
        {
            std::mutex mutex;
            std::unordered_map<std::string, std::shared_ptr<WatchedTexture>, PathHash, PathEqual> textures;
            ULONGLONG started;
            ULONGLONG nextPoll = 0;
            bool polling = false;

            Cache()
            {
                FILETIME time{};
                GetSystemTimeAsFileTime(&time);
                started = FileTime(time);
            }
        };

        Cache& TextureCache()
        {
            // The hooks and their queued callbacks live for the lifetime of the process.
            static auto* cache = new Cache;
            return *cache;
        }

        void PollFile(Cache& cache, WatchedTexture& file)
        {
            const auto stamp = Stat(file.path);
            {
                std::lock_guard lock(cache.mutex);
                if (!file.observed) {
                    file.observed = true;
                    file.lastObserved = stamp;
                    if (stamp && stamp->modified >= cache.started) file.requested = true;
                } else if (file.lastObserved != stamp) {
                    file.lastObserved = stamp;
                    file.requested = true;
                    if (!stamp) {
                        file.loaded.reset();
                        file.contents.reset();
                        for (auto& view : file.views) {
                            view.resourceAttempted = false;
                            if (view.key.missing == MissingTexturePolicy::useFallback) {
                                view.current.Reset();
                                view.fromResource = false;
                                view.attempted = 0;
                            }
                        }
                    }
                    return;  // Let temporary files and non-atomic writes settle.
                }
                if (!stamp || !file.requested) return;
            }

            auto contents = ReadFileContents(file.path, *stamp);
            if (!contents) return;

            std::lock_guard lock(cache.mutex);
            if (file.loaded != stamp) {
                file.loaded = stamp;
                ++file.revision;
            }
            file.received = GetTickCount64();
            file.contents = std::move(contents);
            file.requested = false;
        }

        void CALLBACK PollTextures(PTP_CALLBACK_INSTANCE, void* data) noexcept
        {
            auto& cache = *static_cast<Cache*>(data);
            try {
                std::vector<std::shared_ptr<WatchedTexture>> files;
                {
                    std::lock_guard lock(cache.mutex);
                    const auto now = GetTickCount64();
                    for (const auto& entry : cache.textures) {
                        const auto& file = entry.second;
                        // Only active paths need a half-second filesystem poll.
                        if (!file->path.empty() && now - file->lastUse < 5000) files.push_back(file);
                    }
                }
                for (const auto& file : files) PollFile(cache, *file);
            } catch (...) {
                // An unsuccessful scan keeps the resources already in use.
            }
            std::lock_guard lock(cache.mutex);
            cache.polling = false;
        }

        void SchedulePoll(Cache& cache, ULONGLONG now)
        {
            if (cache.polling || now < cache.nextPoll) return;
            cache.nextPoll = now + pollMilliseconds;
            cache.polling = TrySubmitThreadpoolCallback(PollTextures, &cache, nullptr) != FALSE;
        }
    }

    // The NIF worker drives expiration even when the last named draw has ended.
    // Move ownership out of the mutex before releasing potentially large allocations.
    void MaintainTextureCache(void (*report)(const char*))
    {
        auto& cache = TextureCache();
        std::vector<std::shared_ptr<WatchedTexture>> expired;
        std::vector<std::shared_ptr<FileBytes>> bytes;
        std::vector<TextureView> views;
        size_t paths{}, live{}, resident{};
        {
            std::lock_guard lock(cache.mutex);
            const auto now = GetTickCount64();
            std::erase_if(cache.textures,[&](auto& item){
                auto& file = *item.second;
                // An upload or poll may still be using a reference to this entry.
                if (item.second.use_count() == 1) {
                    if (now-file.lastUse > keepMilliseconds) {
                        expired.push_back(item.second);
                        return true;
                    }
                    if (file.contents && now-file.received > 5000) bytes.push_back(std::move(file.contents));
                    std::erase_if(file.views,[&](TextureView& view) {
                        if (now-view.lastUse <= keepMilliseconds) return false;
                        views.push_back(std::move(view));
                        return true;
                    });
                }
                if (file.contents) resident += file.contents->size();
                for (const auto& v:file.views) live += v.current.Get()!=nullptr;
                return false;
            });
            paths = cache.textures.size();
        }
        if (report) {
            char line[192]{};
            std::snprintf(line,sizeof(line),"Cache94 DDS paths=%zu live=%zu cpuBytes=%zu expired=%zu\n",
                paths,live,resident,expired.size());
            report(line);
        }
    }

    void InitializeTextureReload(std::uintptr_t gameBase)
    {
        resourceGameBase = gameBase;
        (void)TextureCache();
    }

    ComPtr<ID3D11ShaderResourceView> ReloadTexture(ID3D11Device* device, std::string_view texturePath,
        DXGI_FORMAT originalFormat, TextureColorSpace colorSpace, bool cube, bool loadOnFirstUse,
        bool* loadedFromGameResource, MissingTexturePolicy missing, bool immediateNamedMask)
    {
        if (loadedFromGameResource) *loadedFromGameResource = false;
        if (!device || texturePath.empty() || texturePath.size() > 2048) return {};
        auto keyPath = texturePath;
        if (StartsPath(keyPath, "data\\")) {
            keyPath.remove_prefix(5);
            if (!StartsPath(keyPath, "textures\\")) return {};
        }
        if (StartsPath(keyPath, "textures\\")) keyPath.remove_prefix(9);
        if (keyPath.empty()) return {};
        auto& cache = TextureCache();
        const ViewKey key{ device, originalFormat, colorSpace, cube, missing };
        const auto matches = [&](const TextureView& view) { return view.key == key; };
        std::shared_ptr<WatchedTexture> file;
        std::shared_ptr<FileBytes> contents;
        std::uint64_t revision = 0;
        bool tryMountedResource = false, readFromArchive = false;
        {
            std::lock_guard lock(cache.mutex);
            auto it = cache.textures.find(keyPath);
            if (it == cache.textures.end()) {
                auto watch = std::make_shared<WatchedTexture>();
                watch->path = TexturePath(texturePath);
                it = cache.textures.emplace(keyPath, std::move(watch)).first;
            }
            file = it->second;
            file->lastUse = GetTickCount64();
            if (file->path.empty()) return {};
            auto view = std::find_if(file->views.begin(), file->views.end(), matches);
            if (view == file->views.end()) {
                file->views.push_back({ key });
                view = file->views.end() - 1;
            }
            view->lastUse = file->lastUse;
            if (!file->contents && ((loadOnFirstUse && !file->loaded) || view->attempted != file->revision)) {
                file->requested = true;
            }
            SchedulePoll(cache, file->lastUse);
            if (file->contents && view->attempted != file->revision) {
                contents = file->contents;
                revision = file->revision;
                view->attempted = revision;
            } else if (loadedFromGameResource && resourceGameBase && ((immediateNamedMask && !view->current) || (file->observed && !file->lastObserved)) &&
                !view->resourceAttempted) {
                view->resourceAttempted = true;
                tryMountedResource = true;
            } else {
                if (loadedFromGameResource) *loadedFromGameResource = view->fromResource;
                return view->current;
            }
        }

        if (tryMountedResource) {
            const auto loose = immediateNamedMask ? Stat(file->path) : std::optional<Stamp>{};
            if (loose) contents = ReadFileContents(file->path,*loose);
            if (!contents) { contents = ReadMountedResource(file->path); readFromArchive = true; }
        }
        auto replacement = contents ? CreateView(device, *contents, originalFormat, colorSpace, cube) : ComPtr<ID3D11ShaderResourceView>{};
        std::lock_guard lock(cache.mutex);
        auto view = std::find_if(file->views.begin(), file->views.end(), matches);
        if ((replacement || missing == MissingTexturePolicy::useFallback) &&
            (tryMountedResource ? !view->current : view->attempted == revision)) {
            view->current = std::move(replacement);
            view->fromResource = readFromArchive && view->current.Get();
        }
        if (!tryMountedResource && file->revision == revision && std::all_of(file->views.begin(), file->views.end(),
                [revision](const TextureView& entry) { return entry.attempted == revision; })) {
            file->contents.reset();
        }
        if (loadedFromGameResource) *loadedFromGameResource = view->fromResource;
        return view->current;
    }
}
