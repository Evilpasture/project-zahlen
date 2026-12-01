// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Bridges the COM provider the host installed to the native seam the engine's
// asset manager speaks, and keeps a reference so the host may drop its own.
//
// This is the only place where "a host-supplied capability" and "engine-native
// asset I/O" meet; nothing under src/engine/ outside this directory names a COM
// type, and AssetManager only ever sees ZHLN::AssetFileSource.

#include <Zahlen/COM/IAssetFileProvider.hpp>
#include <Zahlen/COM/IAssetLibrary.hpp>
#include <Zahlen/Core/AssetFileSource.hpp>
#include <Zahlen/Core/COM/Ref.hpp>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <utility>

namespace ZHLN {

class ComAssetFileSource final: public AssetFileSource {
  public:
    explicit ComAssetFileSource(COM::Ref<COM::IAssetFileProvider> provider) noexcept: _provider(std::move(provider)) {
    }

    [[nodiscard]] auto MountPak(std::string_view hostPath) -> std::expected<void, ErrorCode> override {
        const COM::Result<void> mounted = _provider->MountPak(COM::StringView(hostPath));
        if (!mounted.HasValue()) {
            return std::unexpected(mounted.error);
        }
        return {};
    }

    [[nodiscard]] auto
        MountDirectory(std::string_view hostPath, std::string_view virtualPrefix, bool caseInsensitive) -> std::expected<void, ErrorCode> override {
        const COM::Result<void> mounted = _provider->MountDirectory(COM::StringView(hostPath), COM::StringView(virtualPrefix), caseInsensitive);
        if (!mounted.HasValue()) {
            return std::unexpected(mounted.error);
        }
        return {};
    }

    [[nodiscard]] auto UnmountDirectory(std::string_view hostPath) -> std::expected<void, ErrorCode> override {
        const COM::Result<void> unmounted = _provider->UnmountDirectory(COM::StringView(hostPath));
        if (!unmounted.HasValue()) {
            return std::unexpected(unmounted.error);
        }
        return {};
    }

    [[nodiscard]] auto Exists(std::string_view virtualPath) const noexcept -> bool override {
        return _provider->VirtualFileExists(COM::StringView(virtualPath));
    }

    [[nodiscard]] auto FileSize(std::string_view virtualPath) const -> std::expected<uint64_t, ErrorCode> override {
        const COM::Result<uint64_t> size = _provider->VirtualFileSize(COM::StringView(virtualPath));
        if (!size.HasValue()) {
            return std::unexpected(size.error);
        }
        return size.value;
    }

    [[nodiscard]] auto Open(std::string_view virtualPath, AssetFileView& out) -> std::expected<void, ErrorCode> override {
        const COM::Result<COM::IVirtualFile*> opened = _provider->OpenVirtualFileRaw(COM::StringView(virtualPath));
        if (!opened.HasValue()) {
            return std::unexpected(opened.error);
        }
        // The provider's reference becomes the pin: it keeps the bytes alive and
        // Close() gives it back, so nothing is copied on the way through.
        COM::IVirtualFile*               file  = opened.value;
        const COM::Span<const std::byte> bytes = file->Bytes();
        out = AssetFileView {.bytes = std::span<const std::byte>(bytes.data, bytes.size), .zeroCopy = file->IsZeroCopy(), .pin = file};
        return {};
    }

    void Close(const void* pin) noexcept override {
        if (pin != nullptr) {
            const_cast<COM::IVirtualFile*>(static_cast<const COM::IVirtualFile*>(pin))->Release();
        }
    }

  private:
    COM::Ref<COM::IAssetFileProvider> _provider;
};

} // namespace ZHLN
