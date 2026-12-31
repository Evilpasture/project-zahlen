// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Screenshot.hpp"
#include <Image/Image.hpp>
#include <Zahlen/COM/IEngine.hpp>
#include <Zahlen/COM/IWindowHost.hpp>
#include <Zahlen/COM/IGraphicsDevice.hpp>
#include <Zahlen/Core/COM/ArrayView.hpp>
#include <Zahlen/Core/COM/Types.hpp>
#include <Zahlen/Core/Math.hpp>
#include <Zahlen/Render/CapturedFrame.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>
#include <vector>

auto ZHLN::Screenshot::CaptureBuffer::Read(IGraphicsDevice& graphics, Extent2D extent)
    -> std::expected<const CapturedFrame*, Error> {
    std::vector<uint8_t> reused;
    if (_frame) {
        reused = std::move(*_frame).TakePixels();
        _frame.reset();
    }
    const uint64_t texels = uint64_t(extent.width) * extent.height;
    if (!texels || texels > reused.max_size() / 8) return std::unexpected(Error::InvalidArgument);
    // `extent` is an upper-bound estimate; the capture reports what was read back.
    const auto image = graphics.AcquireCapturedImage();
    if (!image.HasValue()) return std::unexpected(Error::ReadFailed);
    const CapturedImage captured = image.Value();
    if (captured.pixels == nullptr) return std::unexpected(Error::ReadFailed);
    const COM::Ref<COM::IArrayView<uint8_t>> view  = COM::AdoptArrayView<uint8_t>(captured.pixels);
    const COM::Span<const uint8_t>           items = view->Items();
    if (items.data() == nullptr) return std::unexpected(Error::InvalidArgument);
    reused.assign(items.data(), items.data() + items.size());
    auto created = CapturedFrame::Create(captured.extent, captured.format, std::move(reused));
    if (!created) return std::unexpected(Error::InvalidArgument);
    _frame.emplace(std::move(*created));
    return &*_frame;
}

auto ZHLN::Screenshot::WritePNG(std::string_view path, const ZHLN::CapturedFrame& frame) -> bool {
    const Extent2D extent = frame.Extent();
    const auto     format = frame.Format();
    const auto     pixels = frame.Pixels();
    if (path.empty() ||
        extent.width > static_cast<uint32_t>(std::numeric_limits<int>::max() / 3) ||
        extent.height > static_cast<uint32_t>(std::numeric_limits<int>::max())) return false;

    // PNG's RGB bytes are display referred; apply the same HDR conversion as
    // tests/helpers/HeadlessEngineFixture.hpp when a wide capture is returned.
    std::vector<uint8_t> rgb(frame.PixelCount() * 3);
    for (size_t i = 0; i < frame.PixelCount(); ++i) {
        for (size_t c = 0; c < 3; ++c) {
            if (format == ZHLN::PixelFormat::Rgba16F) {
                uint16_t half;
                std::memcpy(&half, pixels.data() + i * 8 + c * 2, sizeof(half));
                const float linear = ZHLN::Math::HalfToFloat(half);
                const float toned = ZHLN::Math::AcesFilm(linear * ZHLN::kCaptureExposure);
                rgb[i * 3 + c] = static_cast<uint8_t>((std::isfinite(toned) ? std::clamp(toned, 0.0f, 1.0f) : 0.0f) * 255.0f);
            } else {
                rgb[i * 3 + c] = pixels[i * frame.BytesPerPixel() + c];
            }
        }
    }

    return ZHLN::Image::WritePNG(path, rgb, extent.width, extent.height, 3).has_value();
}

void ZHLN::Screenshot::CaptureLayer::Start(IEngine&) noexcept {
    if (_outcome != nullptr) *_outcome = {};
}

void ZHLN::Screenshot::CaptureLayer::AfterTick(IEngine& engine) {
    if (_outcome == nullptr || _outcome->Attempted()) return;
    const std::string_view path = _boundPath != nullptr ? std::string_view(*_boundPath) : std::string_view(_path);
    if (path.empty()) return;
    const uint32_t configured = _boundAfterFrames != nullptr ? *_boundAfterFrames : _afterFrames;
    const uint32_t target     = configured ? configured : 1u;
    if (engine.CurrentFrame() < target) return;

    auto* graphics = engine.Graphics();
    if (graphics == nullptr) {
        *_outcome = CaptureOutcome {.status = CaptureStatus::ReadFailed, .error = Error::InvalidArgument};
        engine.RequestClose();
        return;
    }

    const auto frame = _buffer.Read(*graphics, engine.WindowHost()->WindowExtent(engine.WindowHost()->PrimaryWindow()));
    if (!frame) {
        *_outcome = CaptureOutcome {.status = CaptureStatus::ReadFailed, .error = frame.error()};
    } else {
        *_outcome = CaptureOutcome {
            .status = WritePNG(path, **frame) ? CaptureStatus::Succeeded : CaptureStatus::WriteFailed,
            .extent = (*frame)->Extent(),
        };
    }
    engine.RequestClose();
}
