// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/COM/IAssetFileProvider.hpp
//
// The host's file seam. Everything that can be asked about a virtual path --
// mount, unmount, exists, size, open -- is answered by whichever object the
// host owns, so libzahlen_engine.so performs no file I/O of its own and no unit
// under src/engine/ names a filesystem type.
//
// Loaders take this pointer directly: `IAssetImporter::LoadFromVirtualPath`
// hands the plugin the provider the host installed, and a host that links a
// loader into its own binary passes its provider to that loader itself. Nothing
// reads a file "through the engine" any more; the engine only ever sees bytes
// and cache keys.
//
// `ZHLN::Host::HostAssets` is the ready-made implementation over an
// FS::VirtualFileSystem, and a host that keeps its assets somewhere else
// implements this interface directly. That implementation is host code and
// lives with the host (app/include/Zahlen/HostAssets.hpp): this directory
// declares interfaces, and nothing here names a filesystem.
//
// Implementations are ordinary COM objects: created and destroyed where they
// live, never deleted through the interface.

#include <Zahlen/COM/IVirtualFile.hpp>
#include <Zahlen/COM/Types.hpp>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/ErrorEnum.hpp>
#include <Zahlen/Core/COM/Contract.hpp>
#include <Zahlen/Core/COM/IObject.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <Zahlen/Core/COM/Reflect.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>

namespace ZHLN::COM {

// What a provider can say about a path it would not open.
//
// This is the provider's own vocabulary, not COM::Error: a miss is ordinary
// traffic (an importer probing for an optional sidecar is the normal case), so
// the caller has to be able to tell "there is no such file" from "the archive is
// corrupt" without reading a log, and the provider has to be able to answer
// without writing one.
enum class AssetFileError : uint8_t {
    InvalidArgument ZHLN_ANNOTATION(ZHLN::Description<"The virtual or host path is empty, absolute, or escapes its mount"> {}) = 1,
    NotFound        ZHLN_ANNOTATION(ZHLN::Description<"No mounted file or directory answers to that virtual path"> {}),
    BadArchive      ZHLN_ANNOTATION(ZHLN::Description<"The archive header, table of contents, or entry layout is invalid"> {}),
    MountFailed     ZHLN_ANNOTATION(ZHLN::Description<"The directory or archive could not be mounted, or was not mounted"> {}),
    ReadFailed      ZHLN_ANNOTATION(ZHLN::Description<"The file could not be read or decompressed"> {}),
    FileTooLarge    ZHLN_ANNOTATION(ZHLN::Description<"The file exceeds the caller's or the archive's size limit"> {}),
    AllocationFailed ZHLN_ANNOTATION(ZHLN::Description<"A handle for the opened file could not be allocated"> {}),
};

} // namespace ZHLN::COM

// The opt-in that makes this enum a vocabulary rather than a bag of numbers.
//
// It is declared *here*, before any `Result<T, AssetFileError>` in this header is
// instantiated: an explicit specialization has to precede its first use, and
// `Result`/`ErrorDetail` are entitled to ask `EnableErrorEnum<E>` about their own
// E. Putting it at the bottom of the file worked only for as long as nothing in
// the interface above touched the variable template.
template <>
inline constexpr bool ZHLN::EnableErrorEnum<ZHLN::COM::AssetFileError> = true;

namespace ZHLN::COM {

// Paths are the same strings IAssetLibrary takes: `hostPath` is an OS path the
// provider may open, `virtualPath` is what the engine and plugins resolve
// against. Uncompressed archive entries should open zero-copy and pin whatever
// backs the slice for as long as the returned IVirtualFile lives.
struct IAssetFileProvider: IObject {
    [[nodiscard]] virtual Result<void, AssetFileError> MountDirectory(StringView hostPath, StringView virtualPrefix, bool caseInsensitive) noexcept = 0;
    [[nodiscard]] virtual Result<void, AssetFileError> MountPak(StringView hostPath) noexcept                                                       = 0;
    [[nodiscard]] virtual Result<void, AssetFileError> UnmountDirectory(StringView hostPath) noexcept                                               = 0;

    [[nodiscard]] virtual bool                                VirtualFileExists(StringView virtualPath) const noexcept  = 0;
    [[nodiscard]] virtual Result<uint64_t, AssetFileError>    VirtualFileSize(StringView virtualPath) const noexcept    = 0;
    [[nodiscard]] virtual Result<IVirtualFile*, AssetFileError> AcquireVirtualFile(StringView virtualPath) const noexcept = 0;

    // --- Ergonomics: compiled in the consumer's TU, never in the library ---

    // The bytes are borrowed for as long as the returned view lives; a provider
    // that opened a slice of a mapped archive keeps that mapping pinned.
    //
    // A provider that answers success and hands back no handle is violating the
    // interface, and is reported as an allocation failure rather than guessed at.
    [[nodiscard]] auto OpenVirtualFile(StringView virtualPath) const noexcept -> std::expected<Ref<IVirtualFile>, AssetFileError> {
        const Result<IVirtualFile*, AssetFileError> opened = AcquireVirtualFile(virtualPath);
        if (!opened.HasValue()) return std::unexpected(opened.Error());
        if (opened.Value() == nullptr) return std::unexpected(AssetFileError::AllocationFailed);
        return Ref<IVirtualFile>::Adopt(opened.Value());
    }

  protected:
    ~IAssetFileProvider() = default;
};

static_assert(AuditInterfaceABI<IAssetFileProvider>(), "IAssetFileProvider violates the COM ABI rules.");

template <>
struct InterfaceContract<IAssetFileProvider> {
    [[nodiscard]] static consteval auto Hash() noexcept -> uint64_t {
        return CombinedContractHash<IAssetFileProvider, IVirtualFile>();
    }
};

} // namespace ZHLN::COM
