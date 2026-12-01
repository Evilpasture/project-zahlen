// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Zahlen/Core/AssetFileSource.hpp
//
// The engine resolves virtual paths; it does not store them. This is the native
// seam the asset manager speaks: a host installs an implementation (over the
// engine's virtual file system, a pak, or anything else it likes) and every
// mount/unmount/exists/size/open question is answered there. Nothing under
// src/engine/ names a filesystem type, and with no source installed a
// file-backed request fails with AssetFileError::ProviderMissing instead of
// reaching for the host filesystem.
//
// Opened bytes are borrowed, not transferred: `Open` fills an AssetFileView and
// hands back an opaque pin that the caller must return to `Close`. That keeps
// ownership -- and therefore every deallocation -- on the side that created the
// storage, so no shared_ptr, FILE or mapping crosses a module boundary.

#include <Zahlen/Common.h>
#include <Zahlen/Core/Description.hpp>
#include <Zahlen/Core/ErrorCode.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <utility>

namespace ZHLN {

enum class AssetFileError : uint32_t {
    ProviderMissing ZHLN_ANNOTATION(Description<"No asset file source is installed; the host owns asset I/O"> {}) = 1,
};

// A borrowed view of one opened file. `bytes` stays valid until the pin is
// closed; `zeroCopy` distinguishes a slice of a mapped archive from an owned
// buffer, and `pin` is opaque to the engine.
struct AssetFileView {
    std::span<const std::byte> bytes {};
    bool                       zeroCopy = false;
    const void*                pin      = nullptr;
};

class AssetFileSource {
  public:
    AssetFileSource() noexcept                         = default;
    AssetFileSource(const AssetFileSource&)            = delete;
    AssetFileSource& operator=(const AssetFileSource&) = delete;
    virtual ~AssetFileSource()                         = default;

    // `hostPath` is an OS path the source may open; `virtualPrefix` is what the
    // mounted files resolve under.
    [[nodiscard]] virtual auto MountPak(std::string_view hostPath) -> std::expected<void, ErrorCode> = 0;
    [[nodiscard]] virtual auto
        MountDirectory(std::string_view hostPath, std::string_view virtualPrefix, bool caseInsensitive) -> std::expected<void, ErrorCode> = 0;
    [[nodiscard]] virtual auto UnmountDirectory(std::string_view hostPath) -> std::expected<void, ErrorCode>                              = 0;

    [[nodiscard]] virtual auto Exists(std::string_view virtualPath) const noexcept -> bool                        = 0;
    [[nodiscard]] virtual auto FileSize(std::string_view virtualPath) const -> std::expected<uint64_t, ErrorCode> = 0;

    // Fills `out` on success. The caller owns the pin and must pass it back to
    // Close exactly once; the source may keep no other reference to it.
    [[nodiscard]] virtual auto Open(std::string_view virtualPath, AssetFileView& out) -> std::expected<void, ErrorCode> = 0;
    virtual void               Close(const void* pin) noexcept                                                          = 0;
};

// RAII pin over one opened file: gives the pin back on every path out.
class AssetFilePin {
  public:
    AssetFilePin() noexcept = default;
    AssetFilePin(AssetFileSource* source, const AssetFileView& view) noexcept: _source(source), _view(view) {
    }

    ~AssetFilePin() {
        Reset();
    }

    AssetFilePin(const AssetFilePin&)                    = delete;
    auto operator=(const AssetFilePin&) -> AssetFilePin& = delete;

    AssetFilePin(AssetFilePin&& other) noexcept: _source(std::exchange(other._source, nullptr)), _view(std::exchange(other._view, AssetFileView {})) {
    }

    auto operator=(AssetFilePin&& other) noexcept -> AssetFilePin& {
        if (this == &other) {
            return *this;
        }
        Reset();
        _source = std::exchange(other._source, nullptr);
        _view   = std::exchange(other._view, AssetFileView {});
        return *this;
    }

    [[nodiscard]] auto Bytes() const noexcept -> std::span<const std::byte> {
        return _view.bytes;
    }
    [[nodiscard]] auto IsZeroCopy() const noexcept -> bool {
        return _view.zeroCopy;
    }
    [[nodiscard]] auto Empty() const noexcept -> bool {
        return _view.bytes.empty();
    }
    [[nodiscard]] auto Valid() const noexcept -> bool {
        return _source != nullptr;
    }

    void Reset() noexcept {
        if (_source != nullptr && _view.pin != nullptr) {
            _source->Close(_view.pin);
        }
        _source = nullptr;
        _view   = AssetFileView {};
    }

  private:
    AssetFileSource* _source = nullptr;
    AssetFileView    _view {};
};

} // namespace ZHLN
