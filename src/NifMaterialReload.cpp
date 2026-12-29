#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "NifMaterialReload.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <set>
#include <map>
#include <deque>
#include <cstdio>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NativePbr
{
    namespace
    {
        constexpr auto watchListPath = L"Data\\SKSE\\Plugins\\NativePBR\\WatchedNifs.txt";
        constexpr DWORD pollIntervalMs = 400;
        constexpr DWORD maxNifBytes = 128 * 1024 * 1024;
        constexpr std::size_t maxPriorMaterials = 8;
        constexpr std::uint32_t noBlock = 0xFFFFFFFF;

        struct InvalidNif {};

        class Reader
        {
        public:
            explicit Reader(std::span<const char> bytes) : remaining(bytes) {}

            std::span<const char> Take(std::size_t size)
            {
                if (size > remaining.size()) throw InvalidNif{};
                const auto result = remaining.first(size);
                remaining = remaining.subspan(size);
                return result;
            }

            template<class T> T Number()
            {
                const auto bytes = Take(sizeof(T));
                T value;
                std::memcpy(&value, bytes.data(), bytes.size());
                return value;
            }

            void Skip(std::size_t size) { Take(size); }
            std::size_t Left() const { return remaining.size(); }

            std::string_view String()
            {
                const auto bytes = Take(Number<std::uint32_t>());
                return {bytes.data(), bytes.size()};
            }

        private:
            std::span<const char> remaining;
        };

        struct Block
        {
            std::string_view type;
            std::span<const char> data;
        };

        struct Shape
        {
            std::string name;
            std::uint32_t blockIndex;
            NifMaterial current;
            std::vector<NifMaterial> originals;
            bool uniqueName = false;
        };

        std::mutex discoveryLock;
        // Keep negative discoveries out of the permanent live-edit set.
        constexpr std::size_t negativeLimit = 2048;
        constexpr std::size_t idleWatchTarget = 256;
        constexpr ULONGLONG idleWatchMs = 120000;
        std::map<std::wstring, ULONGLONG, std::less<>> discovered;
        std::deque<std::wstring> negative;
        void RememberNegative(std::wstring path)
        {
            std::lock_guard guard(discoveryLock);
            negative.push_back(std::move(path));
            if (negative.size() > negativeLimit) {
                discovered.erase(negative.front());
                negative.pop_front();
            }
        }
        std::vector<std::wstring> pendingFiles;

        struct FileStamp
        {
            std::uint64_t written;
            std::uint64_t size;
            std::uint64_t fileIndex;
            DWORD volume;
            bool operator==(const FileStamp&) const = default;
        };

        struct WatchedNif
        {
            std::wstring path;
            std::optional<FileStamp> stamp;
            std::optional<FileStamp> pending;
            std::vector<Shape> shapes;
            HANDLE directorySignal = INVALID_HANDLE_VALUE;
        };

        struct MaterialOverride
        {
            NifMaterial original;
            NifMaterial current;
        };

        std::string_view TextureName(std::string_view path);
        char CompareChar(char c);

        struct TextureHash {
            using is_transparent = void;
            std::size_t operator()(std::string_view path) const {
                std::size_t hash = 14695981039346656037ull;
                for (char c : TextureName(path)) {
                    hash ^= static_cast<unsigned char>(CompareChar(c));
                    hash *= 1099511628211ull;
                }
                return hash;
            }
        };
        struct TextureEqual {
            using is_transparent = void;
            bool operator()(std::string_view a, std::string_view b) const { return SameTexturePath(a, b); }
        };
        using Overrides = std::unordered_multimap<std::string, MaterialOverride, TextureHash, TextureEqual>;
        std::atomic<std::shared_ptr<const Overrides>> published;
        std::once_flag initialized;
        std::atomic_bool hasOverrides;

        std::optional<FileStamp> ReadFileStamp(HANDLE file)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(file, &info) ||
                (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                return std::nullopt;
            }
            return FileStamp{
                (std::uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime,
                (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                (std::uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow,
                info.dwVolumeSerialNumber
            };
        }

        std::optional<FileStamp> FileInfo(const std::wstring& path)
        {
            // Editors can replace the file while preserving its timestamp and size.
            const auto file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return {};
            const auto stamp = ReadFileStamp(file);
            CloseHandle(file);
            return stamp;
        }

        std::vector<char> ReadBytes(const std::wstring& path, FileStamp stamp, DWORD limit)
        {
            if (!stamp.size || stamp.size > limit) return {};
            const auto file = CreateFileW(path.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (file == INVALID_HANDLE_VALUE) return {};
            std::vector<char> bytes;
            try {
                bytes.resize(static_cast<std::size_t>(stamp.size));
            } catch (...) {
                CloseHandle(file);
                throw;
            }
            DWORD read = 0;
            const bool ok = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr);
            CloseHandle(file);
            if (!ok || read != bytes.size() || FileInfo(path) != stamp) return {};
            return bytes;
        }

        char CompareChar(char c)
        {
            if (c == '/') return '\\';
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c;
        }

        bool PathEqual(std::string_view first, std::string_view second)
        {
            return std::equal(first.begin(), first.end(), second.begin(), second.end(),
                [](char a, char b) { return CompareChar(a) == CompareChar(b); });
        }

        std::string_view TextureName(std::string_view path)
        {
            if (PathEqual(path.substr(0, 5), "data\\")) path.remove_prefix(5);
            if (PathEqual(path.substr(0, 9), "textures\\")) path.remove_prefix(9);
            return path;
        }

        bool SamePaths(const std::array<std::string_view, 4>& paths, const NifMaterial& material)
        {
            for (std::size_t slot = 0; slot < paths.size(); ++slot) {
                if (!SameTexturePath(paths[slot], material.paths[slot])) return false;
            }
            return true;
        }

        auto Views(const NifMaterial& material)
        {
            return std::array<std::string_view, 4>{
                material.paths[0], material.paths[1], material.paths[2], material.paths[3]
            };
        }

        bool SameMaterial(const NifMaterial& first, const NifMaterial& second)
        {
            return first.environmentMap == second.environmentMap && first.hairTint == second.hairTint &&
                (!first.environmentMap || first.scale == second.scale) && SamePaths(Views(first), second) &&
                SameTexturePath(first.emissivePath, second.emissivePath);
        }

        NifMaterial ReadMaterial(std::span<const Block> blocks, std::uint32_t index)
        {
            Reader reader(blocks[index].data);
            const auto type = reader.Number<std::uint32_t>();
            reader.Skip(sizeof(std::uint32_t));  // NiObjectNET name string index
            const auto extras = reader.Number<std::uint32_t>();
            reader.Skip(std::size_t(extras) * sizeof(std::uint32_t) + sizeof(std::uint32_t));
            const auto flags = reader.Number<std::uint32_t>();
            reader.Skip(sizeof(std::uint32_t) + 4 * sizeof(float));  // Shader Flags 2 and UV offset/scale
            const auto textureSet = reader.Number<std::uint32_t>();
            NifMaterial material;
            // Skyrim SE BS 100 BSLightingShaderProperty shader type, not a path heuristic.
            material.hairTint = type == 6;
            material.environmentMap = type == 1 && (flags & 0x80) != 0;
            if (type == 1) {
                // Skip the common BS 100 fields after the texture set reference.
                reader.Skip(56);
                material.scale = reader.Number<float>();
                if (!std::isfinite(material.scale)) throw InvalidNif{};
            }
            if (textureSet == noBlock) return material;
            if (textureSet >= blocks.size() || blocks[textureSet].type != "BSShaderTextureSet") {
                throw InvalidNif{};
            }
            Reader textures(blocks[textureSet].data);
            const auto count = textures.Number<std::uint32_t>();
            if (count > textures.Left() / sizeof(std::uint32_t)) throw InvalidNif{};
            for (std::uint32_t slot = 0; slot < count; ++slot) {
                const auto path = textures.String();
                switch (slot) {
                case 0:
                case 1: material.paths[slot] = path; break;
                case 2: material.emissivePath = path; break;
                case 4:
                case 5: material.paths[slot - 2] = path; break;
                }
            }
            return material;
        }

        struct NifDocument
        {
            std::vector<Block> blocks;
            std::vector<std::string_view> strings;
            std::vector<std::string_view> types;
            std::size_t countOffset = 0;
            std::size_t typeTableOffset = 0;
            std::size_t stringsOffset = 0;
            std::size_t bodyOffset = 0;
            std::size_t footerOffset = 0;
            std::uint32_t groupCount = 0;
        };

        NifDocument ReadDocument(std::span<const char> bytes)
        {
            NifDocument document;
            constexpr std::string_view header = "Gamebryo File Format, Version 20.2.0.7\n";
            Reader reader(bytes);
            const auto text = reader.Take(header.size());
            if (std::string_view(text.data(), text.size()) != header ||
                reader.Number<std::uint32_t>() != 0x14020007 || reader.Number<std::uint8_t>() != 1 ||
                reader.Number<std::uint32_t>() != 12) {
                throw InvalidNif{};
            }
            document.countOffset = bytes.size() - reader.Left();
            const auto blockCount = reader.Number<std::uint32_t>();
            if (reader.Number<std::uint32_t>() != 100 || blockCount > reader.Left() / 6) throw InvalidNif{};
            // Author, process script, and export script are length-prefixed bytes in this stream.
            for (int i = 0; i < 3; ++i) reader.Skip(reader.Number<std::uint8_t>());
            const auto typeCount = reader.Number<std::uint16_t>();
            auto& types = document.types;
            types.resize(typeCount);
            for (auto& type : types) type = reader.String();
            document.typeTableOffset = bytes.size() - reader.Left();
            auto& blocks = document.blocks;
            blocks.resize(blockCount);
            for (auto& block : blocks) {
                const auto typeIndex = reader.Number<std::uint16_t>();
                if (typeIndex >= types.size()) throw InvalidNif{};
                block.type = types[typeIndex];
            }
            std::vector<std::uint32_t> sizes(blockCount);
            for (auto& size : sizes) size = reader.Number<std::uint32_t>();
            document.stringsOffset = bytes.size() - reader.Left();
            const auto stringCount = reader.Number<std::uint32_t>();
            reader.Skip(sizeof(std::uint32_t));  // Maximum string length
            if (stringCount > reader.Left() / sizeof(std::uint32_t)) throw InvalidNif{};
            auto& strings = document.strings;
            strings.resize(stringCount);
            for (auto& string : strings) string = reader.String();
            const auto groupCount = reader.Number<std::uint32_t>();
            reader.Skip(std::size_t(groupCount) * sizeof(std::uint32_t));
            document.groupCount = groupCount;
            document.bodyOffset = bytes.size() - reader.Left();
            for (std::size_t i = 0; i < blocks.size(); ++i) blocks[i].data = reader.Take(sizes[i]);
            document.footerOffset = bytes.size() - reader.Left();
            const auto rootCount = reader.Number<std::uint32_t>();
            reader.Skip(std::size_t(rootCount) * sizeof(std::uint32_t));
            if (reader.Left()) throw InvalidNif{};
            return document;
        }

        bool IsLightingShape(std::string_view type)
        {
            return type == "BSTriShape" || type == "BSSubIndexTriShape" || type == "BSDynamicTriShape";
        }

        std::size_t ShapePropertyOffset(std::span<const char> data)
        {
            Reader reader(data);
            reader.Skip(sizeof(std::uint32_t));
            const auto extras = reader.Number<std::uint32_t>();
            // NiObjectNET controller, NiAVObject fields, bounding sphere and skin reference.
            reader.Skip(std::size_t(extras) * sizeof(std::uint32_t) + 84);
            return data.size() - reader.Left();
        }

        std::vector<Shape> ReadShapes(std::span<const char> bytes)
        {
            const auto document = ReadDocument(bytes);
            const auto& blocks = document.blocks;
            const auto& strings = document.strings;
            std::vector<Shape> shapes;
            for (std::uint32_t index = 0; index < blocks.size(); ++index) {
                const auto& block = blocks[index];
                if (!IsLightingShape(block.type)) continue;
                const auto nameIndex = Reader(block.data).Number<std::uint32_t>();
                const auto property = Reader(block.data.subspan(ShapePropertyOffset(block.data))).Number<std::uint32_t>();
                if (property == noBlock) continue;
                if (property >= blocks.size()) throw InvalidNif{};
                if (blocks[property].type != "BSLightingShaderProperty") continue;
                if (nameIndex != noBlock && nameIndex >= strings.size()) throw InvalidNif{};
                const auto name = nameIndex == noBlock ? std::string_view{} : strings[nameIndex];
                shapes.push_back({std::string(name), index, ReadMaterial(blocks, property), {}});
            }
            std::unordered_map<std::string_view, std::size_t> nameCounts;
            nameCounts.reserve(shapes.size());
            for (const auto& shape : shapes) {
                if (!shape.name.empty()) ++nameCounts[shape.name];
            }
            for (auto& shape : shapes) {
                shape.uniqueName = !shape.name.empty() && nameCounts.at(shape.name) == 1;
            }
            return shapes;
        }

        bool Refresh(WatchedNif& watched, bool initial)
        {
            const auto stamp = FileInfo(watched.path);
            if (!stamp) {
                const bool removed = watched.stamp.has_value();
                watched.stamp.reset();
                watched.pending.reset();


                return removed;
            }
            if (stamp == watched.stamp) {
                watched.pending.reset();
                return false;
            }
            if (!initial && stamp != watched.pending) {
                watched.pending = stamp;
                return false;
            }
            if (!stamp->size || stamp->size > maxNifBytes) return false;
            // Only fault in pages containing NIF headers and material blocks.
            // Large vertex buffers and collision meshes can remain on disk.
            struct Handles {
                HANDLE file = INVALID_HANDLE_VALUE;
                HANDLE mapping = nullptr;
                const char* bytes = nullptr;
                ~Handles() {
                    if (bytes) UnmapViewOfFile(bytes);
                    if (mapping) CloseHandle(mapping);
                    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                }
            } input;
            input.file = CreateFileW(watched.path.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (input.file == INVALID_HANDLE_VALUE) return false;
            if (ReadFileStamp(input.file) != stamp) return false;
            input.mapping = CreateFileMappingW(input.file, nullptr, PAGE_READONLY, 0, 0, nullptr);
            if (!input.mapping) return false;
            input.bytes = static_cast<const char*>(MapViewOfFile(input.mapping, FILE_MAP_READ, 0, 0, 0));
            if (!input.bytes) return false;
            std::span<const char> bytes{input.bytes, static_cast<std::size_t>(stamp->size)};
            std::vector<Shape> shapes;
            try {
                shapes = ReadShapes(bytes);
            } catch (const InvalidNif&) {
                return false;
            }
            if (FileInfo(watched.path) != stamp) return false;
            for (auto& shape : shapes) {
                const auto previous = std::find_if(watched.shapes.begin(), watched.shapes.end(), [&](const Shape& old) {
                    return old.name == shape.name && ((old.uniqueName && shape.uniqueName) ||
                        old.blockIndex == shape.blockIndex);
                });
                if (previous == watched.shapes.end()) continue;
                shape.originals = previous->originals;
                if (previous->current.environmentMap && !SameMaterial(previous->current, shape.current) &&
                    std::none_of(shape.originals.begin(), shape.originals.end(), [&](const NifMaterial& original) {
                        return SameMaterial(original, previous->current);
                    })) {
                    // Preserve the initially loaded material plus a few interim versions.
                    if (shape.originals.size() == maxPriorMaterials) shape.originals.erase(shape.originals.begin() + 1);
                    shape.originals.push_back(previous->current);
                }
            }
            watched.stamp = stamp;
            watched.pending.reset();
            watched.shapes = std::move(shapes);
            return true;
        }

        struct WatchState
        {
            std::vector<WatchedNif> models;
            size_t pinned{};
            void (*maintenance)(CacheLog){};
            CacheLog report{};
            // Explicit watches, edits and pending writes are never evicted.
            size_t Trim(ULONGLONG now)
            {
                if (models.size() <= pinned + idleWatchTarget || published.load(std::memory_order_acquire)) return 0;
                size_t removed = 0;
                auto first = models.begin() + pinned;
                models.erase(std::remove_if(first, models.end(), [&](const WatchedNif& model) {
                    if (models.size() - removed <= pinned + idleWatchTarget || model.pending ||
                        std::any_of(model.shapes.begin(), model.shapes.end(), [](const Shape& s){return !s.originals.empty();}))
                        return false;
                    std::lock_guard guard(discoveryLock);
                    const auto it = discovered.find(model.path);
                    if (it == discovered.end() || now < it->second || now-it->second < idleWatchMs) return false;
                    discovered.erase(it);
                    ++removed;
                    return true;
                }),models.end());
                // Release the peak from loading a large world. Avoid resizing on ordinary churn.
                if (removed && models.capacity() > 4 * models.size()) models.shrink_to_fit();
                return removed;
            }
        };

        void Publish(const WatchState& state)
        {
            // Unedited originals only matter if they might alias a changed material.
            Overrides changed;
            for (const auto& model : state.models) {
                if (!model.stamp) continue;
                for (const auto& shape : model.shapes) {
                    for (const auto& original : shape.originals)
                        if (!SameMaterial(original, shape.current))
                            changed.emplace(original.paths[0], MaterialOverride{original, shape.current});
                }
            }
            if (changed.empty()) {
                hasOverrides.store(false, std::memory_order_release);
                published.store(nullptr, std::memory_order_release);
                return;
            }
            auto overrides = std::make_shared<Overrides>(std::move(changed));
            for (const auto& watched : state.models) {
                if (!watched.stamp) continue;
                for (const auto& shape : watched.shapes) {
                    if (shape.current.environmentMap && overrides->contains(shape.current.paths[0]))
                        overrides->emplace(shape.current.paths[0], MaterialOverride{shape.current, shape.current});
                }
            }
            published.store(std::move(overrides), std::memory_order_release);
            hasOverrides.store(true, std::memory_order_release);
        }

        DWORD WINAPI PollNifs(void* state)
        {
            std::unique_ptr<WatchState> watches(static_cast<WatchState*>(state));
            struct DirectoryWatch {
                HANDLE signal = INVALID_HANDLE_VALUE;
                bool retained = false;
                DirectoryWatch() = default;
                DirectoryWatch(const DirectoryWatch&) = delete;
                DirectoryWatch& operator=(const DirectoryWatch&) = delete;
                ~DirectoryWatch() {
                    if (signal != INVALID_HANDLE_VALUE) FindCloseChangeNotification(signal);
                }
            };
            std::map<std::wstring, DirectoryWatch> directories;
            bool changed = false;
            ULONGLONG nextTrim{}, nextReport{};
            size_t retired{};
            for (;;) {
                Sleep(pollIntervalMs);
                try {
                    std::vector<std::wstring> added;
                    {
                        std::lock_guard guard(discoveryLock);
                        added.swap(pendingFiles);
                    }
                    for (auto& path : added) {
                        WatchedNif model{std::move(path), {}, {}, {}};
                        // Arm directory notifications before reading the first snapshot.
                        const auto directory = model.path.substr(0, model.path.find_last_of(L"\\/"));
                        auto [entry, first] = directories.try_emplace(directory);
                        if (first) entry->second.signal = FindFirstChangeNotificationW(directory.c_str(), FALSE,
                            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
                        model.directorySignal = entry->second.signal;
                        const bool loaded = Refresh(model, true);
                        if (!loaded) {
                            std::lock_guard guard(discoveryLock);
                            discovered.erase(model.path);
                        } else if (std::any_of(model.shapes.begin(), model.shapes.end(),
                                [](const Shape& shape) { return shape.current.environmentMap; })) {
                            changed = changed || published.load(std::memory_order_acquire) != nullptr;
                            watches->models.push_back(std::move(model));
                            entry->second.retained = true;
                        } else {
                            RememberNegative(std::move(model.path));
                        }
                    }
                    // Share a provisional notification across all files in this batch.
                    // Malformed files and meshes without envmaps have no subscriber.
                    if (!added.empty())
                        std::erase_if(directories, [](const auto& item) { return !item.second.retained; });
                    std::set<HANDLE> dirty;
                    // Change notification handles remain signalled until rearmed. In the
                    // common idle case scan a whole group with one non-blocking syscall.
                    HANDLE group[MAXIMUM_WAIT_OBJECTS];
                    DWORD groupSize = 0;
                    auto check = [&] {
                        if (!groupSize) return;
                        if (WaitForMultipleObjects(groupSize, group, FALSE, 0) != WAIT_TIMEOUT) {
                            for (DWORD i = 0; i < groupSize; ++i)
                                if (WaitForSingleObject(group[i], 0) == WAIT_OBJECT_0) dirty.insert(group[i]);
                        }
                        groupSize = 0;
                    };
                    for (auto& [directory, watch] : directories) {
                        if (watch.signal == INVALID_HANDLE_VALUE) continue;
                        group[groupSize++] = watch.signal;
                        if (groupSize == MAXIMUM_WAIT_OBJECTS) check();
                    }
                    check();
                    if (!dirty.empty()) for (auto& [directory, watch] : directories) {
                        auto& signal = watch.signal;
                        if (dirty.contains(signal)) {
                            if (!FindNextChangeNotification(signal)) {
                                for (auto& model : watches->models)
                                    if (model.directorySignal == signal) model.directorySignal = INVALID_HANDLE_VALUE;
                                FindCloseChangeNotification(signal);
                                signal = INVALID_HANDLE_VALUE;
                            }
                        }
                    }
                    for (auto& model : watches->models)
                        if (model.pending || model.directorySignal == INVALID_HANDLE_VALUE || dirty.contains(model.directorySignal))
                            changed = Refresh(model, false) || changed;
                    const auto now = GetTickCount64();
                    if (now >= nextTrim) {
                        nextTrim = now + 10000;
                        const auto count = watches->Trim(now);
                        if (count) {
                            retired += count;
                            std::set<HANDLE> used;
                            for (const auto& model : watches->models)
                                if (model.directorySignal != INVALID_HANDLE_VALUE) used.insert(model.directorySignal);
                            std::erase_if(directories, [&](const auto& item){return !used.contains(item.second.signal);});
                        }
                        auto log = now >= nextReport ? watches->report : nullptr;
                        if (log) {
                            nextReport = now + 60000;
                            char line[192]{};
                            std::snprintf(line,sizeof(line),"Cache94 NIF ms=%llu models=%zu directories=%zu negative=%zu retired=%zu\n",
                                now,watches->models.size(),directories.size(),negative.size(),retired);
                            log(line);
                        }
                        if (watches->maintenance) watches->maintenance(log);
                    }
                    if (changed) {
                        Publish(*watches);
                        changed = false;
                    }
                } catch (const std::bad_alloc&) {
                    // Continue using the last published material snapshot.
                }
            }
        }

        bool IsMeshPath(std::string_view path)
        {
            if (path.size() <= 11 || !PathEqual(path.substr(0, 7), "meshes\\") ||
                !PathEqual(path.substr(path.size() - 4), ".nif")) return false;
            while (!path.empty()) {
                const auto slash = path.find_first_of("/\\");
                const auto segment = path.substr(0, slash);
                if (segment.empty() || segment == "." || segment == ".." ||
                    segment.find_first_of(":*?\"<>|") != std::string_view::npos ||
                    std::any_of(segment.begin(), segment.end(), [](unsigned char ch) { return ch < 32; })) return false;
                if (slash == std::string_view::npos) break;
                path.remove_prefix(slash + 1);
            }
            return true;
        }

        std::vector<WatchedNif> WatchList()
        {
            std::vector<WatchedNif> watches;
            const auto stamp = FileInfo(watchListPath);
            if (!stamp) return watches;
            const auto bytes = ReadBytes(watchListPath, *stamp, 64 * 1024);
            if (bytes.empty()) return watches;
            std::string_view list(bytes.data(), bytes.size());
            if (list.starts_with("\xEF\xBB\xBF")) list.remove_prefix(3);
            while (!list.empty()) {
                const auto end = list.find('\n');
                auto path = list.substr(0, end);
                list.remove_prefix(end == std::string_view::npos ? list.size() : end + 1);
                const auto first = path.find_first_not_of(" \t\r");
                if (first == std::string_view::npos) continue;
                path = path.substr(first, path.find_last_not_of(" \t\r") - first + 1);
                if (PathEqual(path.substr(0, 5), "data\\")) path.remove_prefix(5);
                if (!IsMeshPath(path)) continue;
                const auto chars = static_cast<int>(path.size());
                const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), chars, nullptr, 0);
                if (!length) continue;
                std::wstring filename = L"Data\\";
                const auto prefix = filename.size();
                filename.resize(prefix + length);
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), chars, filename.data() + prefix, length);
                std::replace(filename.begin(), filename.end(), L'/', L'\\');
                if (std::none_of(watches.begin(), watches.end(), [&](const WatchedNif& watch) {
                    return CompareStringOrdinal(watch.path.c_str(), -1, filename.c_str(), -1, TRUE) == CSTR_EQUAL;
                })) {
                    watches.push_back({std::move(filename), {}, {}, {}});
                }
            }
            return watches;
        }
    }

    bool PatchNifMasks(const std::wstring& input, const std::wstring& output,
        const std::vector<NifMaskOverride>& edits)
    {
        if (edits.empty()) return false;
        const auto stamp = FileInfo(input);
        if (!stamp) return false;
        auto bytes = ReadBytes(input, *stamp, maxNifBytes);
        if (bytes.empty()) return false;
        const auto append = [](std::vector<char>& data, auto number) {
            const auto* first = reinterpret_cast<const char*>(&number);
            data.insert(data.end(), first, first + sizeof(number));
        };
        try {
            const auto document = ReadDocument(bytes);
            const auto& blocks = document.blocks;
            if (document.groupCount != 0) return false;
            std::vector<Block> appended;
            std::vector<std::vector<char>> storage;
            storage.reserve(edits.size() * 2);
            std::set<std::uint32_t> selected;
            for (const auto& [index, mask] : edits) {
                if (!selected.insert(index).second || index >= blocks.size() ||
                    !IsLightingShape(blocks[index].type) || mask.empty() || mask.size() > 1024)
                    return false;
                const auto shapeData = blocks[index].data;
                const auto propertyOffset = ShapePropertyOffset(shapeData);
                const auto property = Reader(shapeData.subspan(propertyOffset)).Number<std::uint32_t>();
                if (property >= blocks.size() || blocks[property].type != "BSLightingShaderProperty" ||
                    !ReadMaterial(blocks, property).environmentMap) return false;
                const auto propertyData = blocks[property].data;
                Reader lighting(propertyData);
                lighting.Skip(8);
                const auto extras = lighting.Number<std::uint32_t>();
                lighting.Skip(std::size_t(extras) * 4);
                // A linked controller may target the original shader property.
                if (lighting.Number<std::uint32_t>() != noBlock) return false;
                lighting.Skip(24);
                const auto setOffset = propertyData.size() - lighting.Left();
                const auto set = lighting.Number<std::uint32_t>();
                if (set >= blocks.size() || blocks[set].type != "BSShaderTextureSet") return false;

                // Clone both blocks so another shape sharing either one keeps its slots.
                const auto newSet = static_cast<std::uint32_t>(blocks.size() + appended.size());
                Reader textures(blocks[set].data);
                const auto count = textures.Number<std::uint32_t>();
                if (count < 6 || count > textures.Left() / 4) return false;
                auto& setBytes = storage.emplace_back();
                append(setBytes, count);
                for (std::uint32_t slot = 0; slot < count; ++slot) {
                    const auto previous = textures.String();
                    const auto value = slot == 5 ? std::string_view(mask) : previous;
                    append(setBytes, static_cast<std::uint32_t>(value.size()));
                    setBytes.insert(setBytes.end(), value.begin(), value.end());
                }
                if (textures.Left()) return false;
                appended.push_back({blocks[set].type, setBytes});
                auto& propertyBytes = storage.emplace_back(propertyData.begin(), propertyData.end());
                std::memcpy(propertyBytes.data() + setOffset, &newSet, sizeof(newSet));
                const auto newProperty = newSet + 1;
                appended.push_back({blocks[property].type, propertyBytes});
                const auto shapeOffset = shapeData.data() - bytes.data();
                std::memcpy(bytes.data() + shapeOffset + propertyOffset, &newProperty, sizeof(newProperty));
            }
            std::vector<char> rebuilt(bytes.begin(), bytes.begin() + document.countOffset);
            const auto copy = [&](std::size_t first, std::size_t last) {
                rebuilt.insert(rebuilt.end(), bytes.begin() + first, bytes.begin() + last);
            };
            append(rebuilt, static_cast<std::uint32_t>(blocks.size() + appended.size()));
            copy(document.countOffset + 4, document.typeTableOffset + 2 * blocks.size());
            for (const auto& block : appended) {
                const auto type = std::find(document.types.begin(), document.types.end(), block.type);
                append(rebuilt, static_cast<std::uint16_t>(type - document.types.begin()));
            }
            copy(document.typeTableOffset + 2 * blocks.size(), document.stringsOffset);
            for (const auto& block : appended) append(rebuilt, static_cast<std::uint32_t>(block.data.size()));
            copy(document.stringsOffset, document.footerOffset);
            for (const auto& block : appended) rebuilt.insert(rebuilt.end(), block.data.begin(), block.data.end());
            copy(document.footerOffset, bytes.size());
            const auto validated = ReadShapes(rebuilt);
            for (const auto& [index, mask] : edits) {
                if (std::none_of(validated.begin(), validated.end(), [&](const Shape& shape) {
                    return shape.blockIndex == index && shape.current.paths[3] == mask;
                })) return false;
            }

            const auto file = CreateFileW(output.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            DWORD written = 0;
            const bool ok = rebuilt.size() <= maxNifBytes &&
                WriteFile(file, rebuilt.data(), static_cast<DWORD>(rebuilt.size()), &written, nullptr) &&
                written == rebuilt.size();
            CloseHandle(file);
            if (!ok) DeleteFileW(output.c_str());
            return ok;
        } catch (const InvalidNif&) {
            return false;
        }
    }

    std::optional<std::vector<InspectedNifMaterial>> InspectNifMaterials(const std::wstring& path)
    {
        const auto stamp = FileInfo(path);
        if (!stamp) return std::nullopt;
        const auto bytes = ReadBytes(path, *stamp, maxNifBytes);
        if (bytes.empty()) return std::nullopt;

        try {
            auto shapes = ReadShapes(bytes);
            std::vector<InspectedNifMaterial> result;
            result.reserve(shapes.size());
            for (auto& shape : shapes)
                result.push_back({std::move(shape.name), shape.blockIndex, std::move(shape.current)});
            return result;
        } catch (const InvalidNif&) {
            return std::nullopt;
        }
    }

    bool HasNifMaterialOverrides() { return hasOverrides.load(std::memory_order_acquire); }

    bool SameTexturePath(std::string_view first, std::string_view second)
    {
        return PathEqual(TextureName(first), TextureName(second));
    }

    void ObserveOpenedNif(void* file) noexcept
    {
        try {
            wchar_t local[1024];
            const DWORD length = GetFinalPathNameByHandleW(file, local, ARRAYSIZE(local), FILE_NAME_NORMALIZED);
            if (!length || length >= ARRAYSIZE(local)) return;
            std::lock_guard guard(discoveryLock);
            const auto now = GetTickCount64();
            const auto found = discovered.find(std::wstring_view(local,length));
            if (found != discovered.end()) { found->second = now; return; }
            pendingFiles.emplace_back(local,length);
            discovered.emplace(pendingFiles.back(),now);
        } catch (const std::bad_alloc&) {}
    }

    void InitializeNifMaterialReload(void (*maintenance)(CacheLog), CacheLog report)
    {
        try {
            std::call_once(initialized, [maintenance, report] {
                auto state = std::make_unique<WatchState>();
                state->models = WatchList();
                state->pinned = state->models.size();
                state->maintenance = maintenance;
                state->report = report;
                for (auto& model : state->models) Refresh(model, true);

                // The worker runs until process exit, including for automatically discovered models.
                HMODULE owner;
                if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                    reinterpret_cast<LPCWSTR>(&PollNifs), &owner)) return;
                if (const auto thread = CreateThread(nullptr, 0, PollNifs, state.get(), 0, nullptr)) {
                    state.release();
                    CloseHandle(thread);
                }
            });
        } catch (const std::bad_alloc&) {
            // Optional NIF watching cannot prevent the game from loading its regular materials.
        }
    }

    const NifMaterial* FindReloadedNifMaterial(
        const std::array<std::string_view, 4>& livePaths, float liveScale, std::string_view liveEmissivePath)
    {
        thread_local std::shared_ptr<const Overrides> snapshot;
        snapshot = published.load(std::memory_order_acquire);
        if (!snapshot || livePaths[0].empty()) return nullptr;
        const MaterialOverride* match = nullptr;
        bool exactScale = false;
        bool ambiguous = false;
        const auto [begin, end] = snapshot->equal_range(livePaths[0]);
        for (auto it = begin; it != end; ++it) {
            const auto& candidate = it->second;
            if (!SamePaths(livePaths, candidate.original) ||
                !SameTexturePath(liveEmissivePath, candidate.original.emissivePath)) continue;
            const bool exact = std::fabs(candidate.original.scale - liveScale) < 0.0001f;
            if (exactScale && !exact) continue;
            if (!match || (exact && !exactScale)) {
                match = &candidate;
                exactScale = exact;
                ambiguous = false;
            } else if (!SameMaterial(match->current, candidate.current)) {
                ambiguous = true;
            }
        }
        // A disk edit cannot change the live game's material class. A matching HairTint
        // edit suppresses any Envmap override until the game reloads the actual shape.
        if (!match || ambiguous || match->current.hairTint || SameMaterial(match->original, match->current)) return nullptr;
        return &match->current;
    }
}
