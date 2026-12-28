// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// What the renderer hands back when a frame is captured: pixels in memory, in a
// stated format.
//
// This is the end of the renderer's responsibility. A capture is a GPU readback
// -- a copy from an image into host-visible memory -- and encoding those pixels
// into a file format, writing them to disk, or measuring them are the caller's
// decisions. None of that needs the renderer to know what a path is.
//
// Every capture path yields tightly packed rows: `pixels.size()` is exactly
// `extent.width * extent.height * BytesPerPixel()`, with no row padding to
// stride over.

#include <Zahlen/Math/Geometry2D.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vector>

namespace ZHLN {

enum class PixelFormat : uint8_t {
    Rgb8,
    Rgba8,
    Rgba16F,
};

enum class CapturedFrameError : uint8_t {
    InvalidLayout = 1,
};

// The exposure the renderer's HDR capture path applies before the film curve
// (ZHLN::Math::AcesFilm). Named once so the renderer and anything that
// re-encodes a raw `Rgba16F` frame cannot drift apart.
inline constexpr float kCaptureExposure = 0.015F;

/// Bytes that make up one pixel in the stated format.
[[nodiscard]] constexpr auto BytesPerPixel(PixelFormat format) noexcept -> size_t {
    switch (format) {
        case PixelFormat::Rgb8:
            return 3;
        case PixelFormat::Rgba8:
            return 4;
        case PixelFormat::Rgba16F:
            return 8; // four half-floats
    }
    return 4;
}

/// True when `extent`, `format`, and `byteCount` describe a non-empty,
/// tightly packed buffer with no row padding. Uses division rather than
/// multiplication so huge `uint32_t` extents cannot wrap `size_t`.
[[nodiscard]] constexpr auto HasValidCapturedFrameLayout(
    Extent2D extent, PixelFormat format, size_t byteCount
) noexcept -> bool {
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }
    const size_t bpp = BytesPerPixel(format);
    if (byteCount == 0 || (byteCount % bpp) != 0) {
        return false;
    }
    const size_t texels = byteCount / bpp;
    const size_t width  = static_cast<size_t>(extent.width);
    return (texels % width) == 0 && (texels / width) == static_cast<size_t>(extent.height);
}

// A validated, tightly packed CPU readback image. Default construction is
// deleted and fields are private, so every `CapturedFrame` that exists has
// already passed `HasValidCapturedFrameLayout` in `Create`.
class CapturedFrame {
  public:
    CapturedFrame() = delete;

    [[nodiscard]] static auto Create(Extent2D extent, PixelFormat format, std::vector<uint8_t> pixels) noexcept
        -> std::expected<CapturedFrame, CapturedFrameError> {
        if (!HasValidCapturedFrameLayout(extent, format, pixels.size())) {
            return std::unexpected(CapturedFrameError::InvalidLayout);
        }
        return CapturedFrame {extent, format, std::move(pixels)};
    }

    [[nodiscard]] constexpr auto Extent() const noexcept -> Extent2D {
        return _extent;
    }

    [[nodiscard]] constexpr auto Format() const noexcept -> PixelFormat {
        return _format;
    }

    [[nodiscard]] auto Pixels() const noexcept -> std::span<const uint8_t> {
        return _pixels;
    }

    /// Moves the pixel buffer out for zero-copy handoff or caller-owned reuse.
    [[nodiscard]] auto TakePixels() && noexcept -> std::vector<uint8_t> {
        return std::move(_pixels);
    }

    /// Bytes that make up one pixel in this frame's format.
    [[nodiscard]] constexpr auto BytesPerPixel() const noexcept -> size_t {
        return ZHLN::BytesPerPixel(_format);
    }

    /// Color channels per pixel, which is not the same as bytes for a wide format.
    [[nodiscard]] constexpr auto ChannelCount() const noexcept -> size_t {
        switch (_format) {
            case PixelFormat::Rgb8:
                return 3;
            case PixelFormat::Rgba8:
                return 4;
            case PixelFormat::Rgba16F:
                return 4;
        }
        return 4;
    }

    [[nodiscard]] auto PixelCount() const noexcept -> size_t {
        return static_cast<size_t>(_extent.width) * static_cast<size_t>(_extent.height);
    }

  private:
    CapturedFrame(Extent2D extent, PixelFormat format, std::vector<uint8_t> pixels) noexcept
        : _extent(extent), _format(format), _pixels(std::move(pixels)) {}

    Extent2D             _extent;
    PixelFormat          _format;
    std::vector<uint8_t> _pixels;
};

} // namespace ZHLN
