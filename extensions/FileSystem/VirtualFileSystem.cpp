// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PakFormat.hpp"
#include <Zahlen/Core/HashMap.hpp>
#include <FileSystem/MappedFile.hpp>
#include <FileSystem/VFS.hpp>
#include <condition_variable>
#include <deque>
#include <functional>
#include <thread>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__has_include)
#if __has_include(<zstd.h>)
#include <zstd.h>
#define ZHLN_HAS_ZSTD 1
#else
#define ZHLN_HAS_ZSTD 0
#endif
#else
#define ZHLN_HAS_ZSTD 0
#endif

namespace ZHLN::FS {

namespace {

template <typename Func>
decltype(auto) Lock(std::mutex& mutex, Func&& func) {
    const std::lock_guard<std::mutex> guard(mutex);
    return std::forward<Func>(func)();
}

constexpr uint64_t kMaxPakEntryBytes = 100ULL << 20;

[[nodiscard]] auto ToLowerASCII(std::string_view input) -> std::string {
    std::string out;
    out.reserve(input.size());
    for (const char ch: input) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch + ('a' - 'A')));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

[[nodiscard]] auto EqualsASCII(std::string_view a, std::string_view b, bool caseInsensitive) noexcept -> bool {
    if (a.size() != b.size()) {
        return false;
    }
    if (!caseInsensitive) {
        return a == b;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + ('a' - 'A')) : a[i];
        const char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] + ('a' - 'A')) : b[i];
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

// Normalizes `\` -> `/`, collapses `.` and repeated `/`, and strictly rejects
// empty paths, absolute/drive-rooted paths, NUL bytes, and `..` traversal segments.
[[nodiscard]] auto SanitizeVirtualPath(std::string_view rawPath) -> std::optional<std::string> {
    if (rawPath.empty()) {
        return std::nullopt;
    }
    if (rawPath.front() == '/' || rawPath.front() == '\\') {
        return std::nullopt;
    }
    if (rawPath.size() >= 2 && rawPath[1] == ':') {
        return std::nullopt;
    }

    std::string normalized;
    normalized.reserve(rawPath.size());

    size_t pos = 0;
    while (pos < rawPath.size()) {
        while (pos < rawPath.size() && (rawPath[pos] == '/' || rawPath[pos] == '\\')) {
            ++pos;
        }
        if (pos >= rawPath.size()) {
            break;
        }

        size_t end = pos;
        while (end < rawPath.size() && rawPath[end] != '/' && rawPath[end] != '\\') {
            if (rawPath[end] == '\0') {
                return std::nullopt;
            }
            ++end;
        }

        const std::string_view segment = rawPath.substr(pos, end - pos);
        pos                            = end;

        if (segment == ".") {
            continue;
        }
        if (segment == "..") {
            return std::nullopt;
        }

        if (!normalized.empty()) {
            normalized.push_back('/');
        }
        normalized.append(segment);
    }

    if (normalized.empty()) {
        return std::nullopt;
    }
    return normalized;
}

[[nodiscard]] auto StripMountPrefix(std::string_view sanitizedPath, std::string_view prefix, bool caseInsensitive) noexcept
    -> std::optional<std::string_view> {
    if (prefix.empty()) {
        return sanitizedPath;
    }
    if (sanitizedPath.size() <= prefix.size() + 1 || sanitizedPath[prefix.size()] != '/') {
        return std::nullopt;
    }
    if (!EqualsASCII(sanitizedPath.substr(0, prefix.size()), prefix, caseInsensitive)) {
        return std::nullopt;
    }
    return sanitizedPath.substr(prefix.size() + 1);
}

[[nodiscard]] auto CanonicalizeMountDirectory(std::string_view directoryPath) -> std::expected<std::filesystem::path, VFSError> {
    if (directoryPath.empty()) {
        return std::unexpected(VFSError::InvalidPath);
    }

    std::error_code             ec;
    const std::filesystem::path raw(directoryPath);
    if (!std::filesystem::exists(raw, ec) || ec) {
        return std::unexpected(VFSError::NotFound);
    }
    if (!std::filesystem::is_directory(raw, ec) || ec) {
        return std::unexpected(VFSError::MountFailed);
    }

    std::filesystem::path canon = std::filesystem::weakly_canonical(raw, ec);
    if (ec || canon.empty()) {
        return std::unexpected(VFSError::MountFailed);
    }
    return canon;
}

[[nodiscard]] auto IsPathWithinRoot(const std::filesystem::path& candidate, const std::filesystem::path& canonRoot) -> bool {
    std::error_code             ec;
    const std::filesystem::path canonCandidate = std::filesystem::weakly_canonical(candidate, ec);
    if (ec || canonCandidate.empty()) {
        return false;
    }
    const std::filesystem::path rel = std::filesystem::relative(canonCandidate, canonRoot, ec);
    if (ec || rel.empty()) {
        return false;
    }
    const std::string relStr = rel.generic_string();
    return relStr != ".." && !relStr.starts_with("../");
}

[[nodiscard]] auto ReadHostFile(const std::filesystem::path& full, uint64_t maxBytes) -> std::expected<std::vector<std::byte>, VFSError> {
    std::error_code ec;
    const auto      sz = std::filesystem::file_size(full, ec);
    if (ec) {
        return std::unexpected(VFSError::ReadFailed);
    }
    if (sz > maxBytes || sz > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
        return std::unexpected(VFSError::FileTooLarge);
    }
    if (sz == 0) {
        return std::vector<std::byte> {};
    }

    std::ifstream file(full, std::ios::binary);
    if (!file) {
        return std::unexpected(VFSError::ReadFailed);
    }

    std::vector<std::byte> bytes(static_cast<size_t>(sz));
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(sz));
    if (!file || static_cast<uint64_t>(file.gcount()) != sz) {
        return std::unexpected(VFSError::ReadFailed);
    }
    return bytes;
}

} // namespace

// --- VirtualFile -----------------------------------------------------------

VirtualFile::VirtualFile(std::vector<std::byte> owned) noexcept: _owned(std::move(owned)) {
}

VirtualFile::VirtualFile(std::shared_ptr<const void> storage, std::span<const std::byte> slice) noexcept
    : _storagePin(std::move(storage)), _pinned(slice) {
}

VirtualFile::~VirtualFile() noexcept = default;

VirtualFile::VirtualFile(VirtualFile&& other) noexcept
    : _storagePin(std::move(other._storagePin)), _pinned(other._pinned), _owned(std::move(other._owned)) {
    other._pinned = {};
}

auto VirtualFile::operator=(VirtualFile&& other) noexcept -> VirtualFile& {
    if (this != &other) {
        _storagePin  = std::move(other._storagePin);
        _pinned      = other._pinned;
        _owned       = std::move(other._owned);
        other._pinned = {};
    }
    return *this;
}

auto VirtualFile::Bytes() const noexcept -> std::span<const std::byte> {
    if (_storagePin != nullptr) {
        return _pinned;
    }
    return _owned;
}

auto VirtualFile::Text() const noexcept -> std::string_view {
    const auto bytes = Bytes();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

auto VirtualFile::IsZeroCopy() const noexcept -> bool {
    return _storagePin != nullptr;
}

auto VirtualFile::IntoBytes() && -> std::vector<std::byte> {
    if (_storagePin != nullptr) {
        std::vector<std::byte> copy(_pinned.begin(), _pinned.end());
        _storagePin.reset();
        _pinned = {};
        return copy;
    }
    return std::move(_owned);
}

// --- VirtualFileSystem::Impl -----------------------------------------------

// Everything the VFS actually is: the mounted archives and their catalog, the
// mounted directories and their index, and the two mutexes that guard them.
// None of it is in the public header, so none of it is in a caller's
// recompilation unit.
struct VirtualFileSystem::Impl {
    // One memory-mapped archive that outlives every file slice taken from it.
    // `VirtualFile` only sees the type-erased shared_ptr that keeps it alive.
    struct PakArchive {
        MappedFile mapped;
        uint32_t   version    = 0;
        uint32_t   entryCount = 0;
    };

    struct CatalogEntry {
        PakFormat::PakEntry               entry {};
        std::shared_ptr<const PakArchive> archive;
    };

    struct MountedDirectory {
        std::filesystem::path                                root;
        std::string                                          virtualPrefix;
        bool                                                 caseInsensitive = false;
        mutable std::unordered_map<std::string, std::string> lowerToRel;
    };

    [[nodiscard]] auto MountPak(std::string_view pakFilePath) -> std::expected<void, VFSError>;
    [[nodiscard]] auto MountDirectory(std::string_view directoryPath, MountOptions options) -> std::expected<void, VFSError>;
    [[nodiscard]] auto UnmountDirectory(std::string_view directoryPath) -> std::expected<void, VFSError>;

    [[nodiscard]] auto MountedDirectoryCount() const noexcept -> size_t;

    ~Impl() noexcept {
        {
            std::lock_guard lock(asyncMutex);
            asyncStopping = true;
        }
        asyncCv.notify_all();
        if (asyncWorker.joinable()) {
            asyncWorker.join();
        }
    }

    void               LoadAsync(std::span<AsyncLoad> requests, LoadCounter* counter) const;
    [[nodiscard]] auto LoadSync(uint64_t assetID) const -> std::expected<VirtualFile, VFSError>;
    [[nodiscard]] auto Exists(uint64_t assetID) const noexcept -> bool;
    [[nodiscard]] auto Exists(std::string_view virtualPath) const noexcept -> bool;
    [[nodiscard]] auto FileSize(std::string_view virtualPath) const -> std::expected<uint64_t, VFSError>;
    [[nodiscard]] auto Open(std::string_view virtualPath) const -> std::expected<VirtualFile, VFSError>;

    [[gnu::visibility("hidden")]] auto LoadFromDirectories(uint64_t assetID) const -> std::expected<VirtualFile, VFSError>;
    [[gnu::visibility("hidden")]] auto LoadFromCatalog(uint64_t assetID) const -> std::expected<VirtualFile, VFSError>;
    [[gnu::visibility("hidden")]] auto ResolveMountedFileLocked(const MountedDirectory& mount, std::string_view sanitizedPath, bool allowReindex) const
        -> std::optional<std::filesystem::path>;
    [[gnu::visibility("hidden")]] void IndexDirectoryTreeLocked(const MountedDirectory& mount) const;
    [[gnu::visibility("hidden")]] void RebuildDirectoryIndexLocked() const;

    mutable std::mutex                             asyncMutex;
    mutable std::condition_variable                asyncCv;
    mutable std::deque<std::function<void()>>      asyncQueue;
    mutable std::thread                            asyncWorker;
    mutable bool                                   asyncStopping = false;

    mutable std::mutex                             catalogMutex;
    HashMap<uint64_t, CatalogEntry>                catalog;
    std::vector<std::shared_ptr<const PakArchive>> archives;

    mutable std::mutex                    mountDirMutex;
    std::vector<MountedDirectory>         mountDirs;
    mutable HashMap<uint64_t, std::string> directoryIndex;
};

void VirtualFileSystem::Impl::IndexDirectoryTreeLocked(const MountedDirectory& mount) const {
    if (mount.caseInsensitive) {
        mount.lowerToRel.clear();
    }

    std::error_code ec;
    const auto      options = std::filesystem::directory_options::skip_permission_denied;
    for (std::filesystem::recursive_directory_iterator it(mount.root, options, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) {
            continue;
        }
        const std::filesystem::path rel = std::filesystem::relative(it->path(), mount.root, entryEc);
        if (entryEc) {
            continue;
        }
        const auto sanitizedRel = SanitizeVirtualPath(rel.generic_string());
        if (!sanitizedRel) {
            continue;
        }
        if (mount.caseInsensitive) {
            mount.lowerToRel[ToLowerASCII(*sanitizedRel)] = *sanitizedRel;
        }
        const std::string virtualPath = mount.virtualPrefix.empty() ? *sanitizedRel : (mount.virtualPrefix + "/" + *sanitizedRel);
        directoryIndex.Insert(Hash64(virtualPath), virtualPath);
    }
}

void VirtualFileSystem::Impl::RebuildDirectoryIndexLocked() const {
    directoryIndex.Clear();
    for (const MountedDirectory& mount: mountDirs) {
        IndexDirectoryTreeLocked(mount);
    }
}

auto VirtualFileSystem::Impl::ResolveMountedFileLocked(const MountedDirectory& mount, std::string_view sanitizedPath, bool allowReindex) const
    -> std::optional<std::filesystem::path> {
    const auto rel = StripMountPrefix(sanitizedPath, mount.virtualPrefix, mount.caseInsensitive);
    if (!rel) {
        return std::nullopt;
    }

    std::error_code       ec;
    std::filesystem::path exact = mount.root / std::filesystem::path(*rel);
    if (std::filesystem::is_regular_file(exact, ec) && !ec && IsPathWithinRoot(exact, mount.root)) {
        return exact;
    }

    if (!mount.caseInsensitive) {
        return std::nullopt;
    }

    const std::string lower  = ToLowerASCII(*rel);
    auto              lookup = [&]() -> std::optional<std::filesystem::path> {
        const auto found = mount.lowerToRel.find(lower);
        if (found == mount.lowerToRel.end()) {
            return std::nullopt;
        }
        std::error_code       checkEc;
        std::filesystem::path candidate = mount.root / std::filesystem::path(found->second);
        if (std::filesystem::is_regular_file(candidate, checkEc) && !checkEc && IsPathWithinRoot(candidate, mount.root)) {
            return candidate;
        }
        return std::nullopt;
    };

    if (auto resolved = lookup()) {
        return resolved;
    }
    if (allowReindex) {
        IndexDirectoryTreeLocked(mount);
        return lookup();
    }
    return std::nullopt;
}

auto VirtualFileSystem::Impl::MountPak(std::string_view pakFilePath) -> std::expected<void, VFSError> {
    if (pakFilePath.empty()) {
        return std::unexpected(VFSError::InvalidPath);
    }

    MappedFile mapped = MappedFile::Open(pakFilePath, MapAccess::ReadOnly);
    if (!mapped.IsValid()) {
        return std::unexpected(VFSError::NotFound);
    }
    if (mapped.Size() < sizeof(PakFormat::PakHeader)) {
        return std::unexpected(VFSError::BadArchive);
    }

    PakFormat::PakHeader header {};
    std::memcpy(&header, mapped.Data(), sizeof(PakFormat::PakHeader));
    if (std::memcmp(header.magic, PakFormat::kMagic, PakFormat::kMagicLength) != 0) {
        return std::unexpected(VFSError::BadArchive);
    }
    if (header.version != PakFormat::kVersion) {
        return std::unexpected(VFSError::BadArchive);
    }
    if (header.entryCount > PakFormat::kMaxEntryCount) {
        return std::unexpected(VFSError::BadArchive);
    }
    if (header.tocOffset < sizeof(PakFormat::PakHeader) || header.tocOffset > mapped.Size()) {
        return std::unexpected(VFSError::BadArchive);
    }

    const uint64_t tocBytes = static_cast<uint64_t>(header.entryCount) * sizeof(PakFormat::PakEntry);
    const uint64_t tocEnd   = header.tocOffset + tocBytes;
    if (tocEnd > mapped.Size() || tocEnd < header.tocOffset) {
        return std::unexpected(VFSError::BadArchive);
    }

    const std::byte* tocBase = mapped.Data() + header.tocOffset;
    for (uint32_t i = 0; i < header.entryCount; ++i) {
        PakFormat::PakEntry tmp {};
        std::memcpy(&tmp, tocBase + (static_cast<size_t>(i) * sizeof(PakFormat::PakEntry)), sizeof(PakFormat::PakEntry));
        const uint64_t payloadEnd = tmp.offset + tmp.compressedSize;
        if (payloadEnd > mapped.Size() || payloadEnd < tmp.offset) {
            return std::unexpected(VFSError::BadArchive);
        }
        if (tmp.offset < sizeof(PakFormat::PakHeader) || tmp.offset > header.tocOffset) {
            return std::unexpected(VFSError::BadArchive);
        }
        if (tmp.uncompressedSize > kMaxPakEntryBytes) {
            return std::unexpected(VFSError::BadArchive);
        }
    }

    auto archive        = std::make_shared<PakArchive>();
    archive->version    = header.version;
    archive->entryCount = header.entryCount;
    archive->mapped     = std::move(mapped);

    std::shared_ptr<const PakArchive> sharedArchive = std::move(archive);
    const std::byte*                  dirBase       = sharedArchive->mapped.Data() + header.tocOffset;

    Lock(catalogMutex, [&] {
        for (uint32_t i = 0; i < sharedArchive->entryCount; ++i) {
            PakFormat::PakEntry entry {};
            std::memcpy(&entry, dirBase + (static_cast<size_t>(i) * sizeof(PakFormat::PakEntry)), sizeof(PakFormat::PakEntry));
            catalog.Insert(entry.pathHash, CatalogEntry {.entry = entry, .archive = sharedArchive});
        }
        archives.push_back(std::move(sharedArchive));
    });
    return {};
}

auto VirtualFileSystem::Impl::MountDirectory(std::string_view directoryPath, MountOptions options) -> std::expected<void, VFSError> {
    std::string normalizedPrefix;
    if (!options.virtualPrefix.empty()) {
        const auto sanitized = SanitizeVirtualPath(options.virtualPrefix);
        if (!sanitized) {
            return std::unexpected(VFSError::InvalidPath);
        }
        normalizedPrefix = *sanitized;
    }

    auto canonDir = CanonicalizeMountDirectory(directoryPath);
    if (!canonDir) {
        return std::unexpected(canonDir.error());
    }

    Lock(mountDirMutex, [&] {
        std::erase_if(mountDirs, [&](const MountedDirectory& existing) {
            return existing.root == *canonDir && existing.virtualPrefix == normalizedPrefix;
        });
        MountedDirectory mount {
            .root            = std::move(*canonDir),
            .virtualPrefix   = std::move(normalizedPrefix),
            .caseInsensitive = options.caseInsensitive,
        };
        mountDirs.push_back(std::move(mount));
        IndexDirectoryTreeLocked(mountDirs.back());
    });
    return {};
}

auto VirtualFileSystem::Impl::UnmountDirectory(std::string_view directoryPath) -> std::expected<void, VFSError> {
    if (directoryPath.empty()) {
        return std::unexpected(VFSError::InvalidPath);
    }

    std::error_code       ec;
    std::filesystem::path target = std::filesystem::weakly_canonical(std::filesystem::path(directoryPath), ec);
    if (ec || target.empty()) {
        target = std::filesystem::path(directoryPath).lexically_normal();
    }

    const bool removed = Lock(mountDirMutex, [&]() -> bool {
        const size_t erased = std::erase_if(mountDirs, [&](const MountedDirectory& mount) { return mount.root == target; });
        if (erased == 0) {
            return false;
        }
        RebuildDirectoryIndexLocked();
        return true;
    });
    if (!removed) {
        return std::unexpected(VFSError::MountFailed);
    }
    return {};
}

auto VirtualFileSystem::Impl::MountedDirectoryCount() const noexcept -> size_t {
    return Lock(mountDirMutex, [&]() -> size_t { return mountDirs.size(); });
}

void VirtualFileSystem::Impl::LoadAsync(std::span<AsyncLoad> requests, LoadCounter* counter) const {
    if (requests.empty()) {
        return;
    }

    if (counter != nullptr) {
        counter->remaining.fetch_add(static_cast<uint32_t>(requests.size()), std::memory_order::acq_rel);
    }

    {
        std::lock_guard lock(asyncMutex);
        if (!asyncWorker.joinable()) {
            asyncWorker = std::thread([this]() noexcept {
                for (;;) {
                    std::function<void()> job;
                    {
                        std::unique_lock waitLock(asyncMutex);
                        asyncCv.wait(waitLock, [this]() { return asyncStopping || !asyncQueue.empty(); });
                        if (asyncQueue.empty()) {
                            return;
                        }
                        job = std::move(asyncQueue.front());
                        asyncQueue.pop_front();
                    }
                    job();
                }
            });
        }
        for (AsyncLoad& request: requests) {
            asyncQueue.emplace_back([this, req = &request, counter]() noexcept {
                req->result = LoadSync(req->assetID);
                if (counter != nullptr) {
                    if (counter->remaining.fetch_sub(1, std::memory_order::acq_rel) == 1) {
                        counter->remaining.notify_all();
                    }
                }
            });
        }
    }
    asyncCv.notify_one();
}

auto VirtualFileSystem::Impl::LoadFromDirectories(uint64_t assetID) const -> std::expected<VirtualFile, VFSError> {
    std::optional<std::filesystem::path> resolved;
    Lock(mountDirMutex, [&] {
        if (mountDirs.empty()) {
            return;
        }
        auto resolveByRelPath = [&](std::string_view virtualPath) -> std::optional<std::filesystem::path> {
            for (size_t rev = mountDirs.size(); rev > 0; --rev) {
                if (auto found = ResolveMountedFileLocked(mountDirs[rev - 1], virtualPath, false)) {
                    return found;
                }
            }
            return std::nullopt;
        };

        if (const auto indexed = directoryIndex.Find(assetID)) {
            if (auto found = resolveByRelPath(*indexed)) {
                resolved = std::move(found);
                return;
            }
        }

        // Files may have been added to a mounted directory after MountDirectory().
        RebuildDirectoryIndexLocked();
        if (const auto indexed = directoryIndex.Find(assetID)) {
            resolved = resolveByRelPath(*indexed);
        }
    });

    if (!resolved) {
        return std::unexpected(VFSError::NotFound);
    }

    auto bytes = ReadHostFile(*resolved, kDefaultMaxReadBytes);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    return VirtualFile(std::move(*bytes));
}

auto VirtualFileSystem::Impl::LoadFromCatalog(uint64_t assetID) const -> std::expected<VirtualFile, VFSError> {
    PakFormat::PakEntry               entry {};
    std::shared_ptr<const PakArchive> archive;
    Lock(catalogMutex, [&] {
        if (const auto catEntry = catalog.Find(assetID)) {
            entry   = catEntry->entry;
            archive = catEntry->archive;
        }
    });

    if (!archive || !archive->mapped.IsValid()) {
        return std::unexpected(VFSError::NotFound);
    }
    const uint64_t endOffset = entry.offset + entry.compressedSize;
    if (entry.offset > archive->mapped.Size() || endOffset > archive->mapped.Size() || endOffset < entry.offset) {
        return std::unexpected(VFSError::BadArchive);
    }

    if (entry.compression == PakFormat::kCompressionStored) {
        if (entry.uncompressedSize > entry.compressedSize) {
            return std::unexpected(VFSError::BadArchive);
        }
        const auto slice = archive->mapped.Bytes().subspan(static_cast<size_t>(entry.offset), static_cast<size_t>(entry.uncompressedSize));
        // The pin is the archive, type-erased: the handle keeps the mapping alive
        // without knowing that is what it is holding.
        return VirtualFile(std::move(archive), slice);
    }

    if (entry.compression == PakFormat::kCompressionZstd) {
        if (entry.uncompressedSize == 0) {
            return VirtualFile(std::vector<std::byte> {});
        }
#if ZHLN_HAS_ZSTD
        std::vector<std::byte> out(static_cast<size_t>(entry.uncompressedSize));
        const char*            payloadRaw = archive->mapped.Chars().data() + entry.offset;
        const size_t           res        = ZSTD_decompress(out.data(), out.size(), payloadRaw, entry.compressedSize);
        if (ZSTD_isError(res) || res != out.size()) {
            return std::unexpected(VFSError::ReadFailed);
        }
        return VirtualFile(std::move(out));
#else
        return std::unexpected(VFSError::ReadFailed);
#endif
    }

    return std::unexpected(VFSError::BadArchive);
}

auto VirtualFileSystem::Impl::LoadSync(uint64_t assetID) const -> std::expected<VirtualFile, VFSError> {
    auto fromDir = LoadFromDirectories(assetID);
    if (fromDir) {
        return fromDir;
    }
    if (fromDir.error() != VFSError::NotFound) {
        return fromDir;
    }
    return LoadFromCatalog(assetID);
}

auto VirtualFileSystem::Impl::Exists(uint64_t assetID) const noexcept -> bool {
    const bool inDirs = Lock(mountDirMutex, [&]() -> bool {
        if (mountDirs.empty()) {
            return false;
        }
        auto existsAtVirtualPath = [&](std::string_view virtualPath) -> bool {
            for (size_t rev = mountDirs.size(); rev > 0; --rev) {
                if (ResolveMountedFileLocked(mountDirs[rev - 1], virtualPath, false).has_value()) {
                    return true;
                }
            }
            return false;
        };

        if (const auto indexed = directoryIndex.Find(assetID)) {
            if (existsAtVirtualPath(*indexed)) {
                return true;
            }
        }

        RebuildDirectoryIndexLocked();
        if (const auto indexed = directoryIndex.Find(assetID)) {
            return existsAtVirtualPath(*indexed);
        }
        return false;
    });
    if (inDirs) {
        return true;
    }

    return Lock(catalogMutex, [&]() -> bool { return catalog.Find(assetID).has_value(); });
}

auto VirtualFileSystem::Impl::Exists(std::string_view virtualPath) const noexcept -> bool {
    const auto sanitized = SanitizeVirtualPath(virtualPath);
    if (!sanitized) {
        return false;
    }

    const bool inDirs = Lock(mountDirMutex, [&]() -> bool {
        for (size_t rev = mountDirs.size(); rev > 0; --rev) {
            if (ResolveMountedFileLocked(mountDirs[rev - 1], *sanitized, true).has_value()) {
                directoryIndex.Insert(Hash64(*sanitized), *sanitized);
                return true;
            }
        }
        return false;
    });
    if (inDirs) {
        return true;
    }

    const uint64_t id = Hash64(*sanitized);
    return Lock(catalogMutex, [&]() -> bool { return catalog.Find(id).has_value(); });
}

auto VirtualFileSystem::Impl::FileSize(std::string_view virtualPath) const -> std::expected<uint64_t, VFSError> {
    const auto sanitized = SanitizeVirtualPath(virtualPath);
    if (!sanitized) {
        return std::unexpected(VFSError::InvalidPath);
    }

    std::optional<std::filesystem::path> mounted;
    Lock(mountDirMutex, [&] {
        for (size_t rev = mountDirs.size(); rev > 0; --rev) {
            if (auto found = ResolveMountedFileLocked(mountDirs[rev - 1], *sanitized, true)) {
                directoryIndex.Insert(Hash64(*sanitized), *sanitized);
                mounted = std::move(found);
                return;
            }
        }
    });
    if (mounted) {
        std::error_code ec;
        const auto      sz = std::filesystem::file_size(*mounted, ec);
        if (ec) {
            return std::unexpected(VFSError::ReadFailed);
        }
        return static_cast<uint64_t>(sz);
    }

    const uint64_t id = Hash64(*sanitized);
    return Lock(catalogMutex, [&]() -> std::expected<uint64_t, VFSError> {
        if (const auto catEntry = catalog.Find(id)) {
            if (catEntry->archive && catEntry->archive->mapped.IsValid()) {
                return catEntry->entry.uncompressedSize;
            }
        }
        return std::unexpected(VFSError::NotFound);
    });
}

auto VirtualFileSystem::Impl::Open(std::string_view virtualPath) const -> std::expected<VirtualFile, VFSError> {
    const auto sanitized = SanitizeVirtualPath(virtualPath);
    if (!sanitized) {
        return std::unexpected(VFSError::InvalidPath);
    }

    std::optional<std::filesystem::path> mounted;
    Lock(mountDirMutex, [&] {
        for (size_t rev = mountDirs.size(); rev > 0; --rev) {
            if (auto found = ResolveMountedFileLocked(mountDirs[rev - 1], *sanitized, true)) {
                directoryIndex.Insert(Hash64(*sanitized), *sanitized);
                mounted = std::move(found);
                return;
            }
        }
    });
    if (mounted) {
        auto bytes = ReadHostFile(*mounted, kDefaultMaxReadBytes);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        return VirtualFile(std::move(*bytes));
    }

    return LoadFromCatalog(Hash64(*sanitized));
}

// --- VirtualFileSystem -----------------------------------------------------

VirtualFileSystem::VirtualFileSystem(): _impl(std::make_unique<Impl>()) {
}

VirtualFileSystem::~VirtualFileSystem() = default;

VirtualFileSystem::VirtualFileSystem(VirtualFileSystem&& other) noexcept            = default;
auto VirtualFileSystem::operator=(VirtualFileSystem&& other) noexcept -> VirtualFileSystem& = default;

auto VirtualFileSystem::MountPak(std::string_view pakFilePath) -> std::expected<void, VFSError> {
    return _impl->MountPak(pakFilePath);
}

auto VirtualFileSystem::MountDirectory(std::string_view directoryPath, MountOptions options) -> std::expected<void, VFSError> {
    return _impl->MountDirectory(directoryPath, options);
}

auto VirtualFileSystem::UnmountDirectory(std::string_view directoryPath) -> std::expected<void, VFSError> {
    return _impl->UnmountDirectory(directoryPath);
}

auto VirtualFileSystem::MountedDirectoryCount() const noexcept -> size_t {
    return _impl->MountedDirectoryCount();
}

void VirtualFileSystem::LoadAsync(std::span<AsyncLoad> requests, LoadCounter* counter) const {
    _impl->LoadAsync(requests, counter);
}

auto VirtualFileSystem::LoadSync(uint64_t assetID) const -> std::expected<VirtualFile, VFSError> {
    return _impl->LoadSync(assetID);
}

auto VirtualFileSystem::Exists(uint64_t assetID) const noexcept -> bool {
    return _impl->Exists(assetID);
}

auto VirtualFileSystem::Exists(std::string_view virtualPath) const noexcept -> bool {
    return _impl->Exists(virtualPath);
}

auto VirtualFileSystem::FileSize(std::string_view virtualPath) const -> std::expected<uint64_t, VFSError> {
    return _impl->FileSize(virtualPath);
}

auto VirtualFileSystem::Open(std::string_view virtualPath) const -> std::expected<VirtualFile, VFSError> {
    return _impl->Open(virtualPath);
}

auto VirtualFileSystem::ReadBytes(std::string_view virtualPath, uint64_t maxBytes) const -> std::expected<std::vector<std::byte>, VFSError> {
    const auto size = _impl->FileSize(virtualPath);
    if (!size) {
        return std::unexpected(size.error());
    }
    if (*size > maxBytes) {
        return std::unexpected(VFSError::FileTooLarge);
    }
    auto file = _impl->Open(virtualPath);
    if (!file) {
        return std::unexpected(file.error());
    }
    return std::move(*file).IntoBytes();
}

auto VirtualFileSystem::ReadText(std::string_view virtualPath, uint64_t maxBytes) const -> std::expected<std::string, VFSError> {
    const auto size = _impl->FileSize(virtualPath);
    if (!size) {
        return std::unexpected(size.error());
    }
    if (*size > maxBytes) {
        return std::unexpected(VFSError::FileTooLarge);
    }
    auto file = _impl->Open(virtualPath);
    if (!file) {
        return std::unexpected(file.error());
    }
    return std::string(file->Text());
}

} // namespace ZHLN::FS
