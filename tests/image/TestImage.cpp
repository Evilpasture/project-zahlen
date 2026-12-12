// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "TestsFramework.hpp"
#include <Image/Image.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace ZHLN::Test {

namespace {

using namespace ZHLN::Image;

} // namespace

// The image codec is a pure function of its input, so this suite asserts
// behaviour only: no engine, no capture, no main(). ztest discovers test_*
// free functions through the generated epilogue TU.
void test_image_codec_roundtrip_and_rejection() {
    const std::array<uint8_t, 16> rgba {255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 0, 1, 2, 3, 4};

    const auto png = EncodePNGToMemory(rgba, 2, 2);
    ExpectTrue(png.has_value());
    if (!png) {
        return;
    }

    const auto image = DecodeRGBA8(*png);
    ExpectTrue(image && image->width == 2 && image->height == 2 && std::ranges::equal(image->pixels, rgba));
    if (!image) {
        return;
    }

    const auto info = Inspect(*png);
    ExpectTrue(info && info->channels == 4);

    const auto hdr = IsHDR(*png);
    ExpectTrue(hdr && !*hdr);

    const auto floats = DecodeFloatRGBA(*png);
    ExpectTrue(floats && floats->pixels[0] == 1.0f && floats->pixels[3] == 1.0f);

    // A four-channel request from a one-channel source stays padded, not squashed.
    const std::array<uint8_t, 8> gray {11, 22, 0, 0, 33, 44, 0, 0};
    const auto                   padded  = EncodePNGToMemory(gray, 2, 2, 1, 4);
    const auto decoded = padded ? DecodeRGBA8(*padded) : std::expected<RGBA8, Error>(std::unexpected(Error::EncodeFailed));
    ExpectTrue(
        decoded && decoded->pixels[0] == 11 && decoded->pixels[4] == 22 && decoded->pixels[8] == 33 && decoded->pixels[12] == 44
        && decoded->pixels[3] == 255
    );

    // Every rejection path reports failure rather than a partial image.
    ExpectTrue(!(DecodeRGBA8({})));
    ExpectTrue(!(DecodeFloatRGBA({})));
    ExpectTrue(!(Inspect({})));
    ExpectTrue(!(IsHDR(rgba)));
    ExpectTrue(!(DecodeRGBA8(rgba)));
    ExpectTrue(!(DecodeRGBA8(std::span(*png).first(12))));
    ExpectTrue(!(EncodePNGToMemory(rgba, 0, 1)));
    ExpectTrue(!(EncodePNGToMemory(rgba, 1, 1, 5)));
    ExpectTrue(!(EncodePNGToMemory(rgba, 2, 2, 4, 4)));
    ExpectTrue(!(EncodePNGToMemory(rgba, 3, 3)));
    ExpectTrue(!(EncodePNGToMemory(rgba, UINT32_MAX, UINT32_MAX)));
    ExpectTrue(!(ReadRGBA8("")));
    ExpectTrue(!(WritePNG("", rgba, 2, 2)));
    ExpectTrue(!(WritePNG(std::string_view("a\0b", 3), rgba, 2, 2)));

    const auto path = std::filesystem::temp_directory_path()
                    / ("zahlen-image-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".png");
    ExpectTrue(WritePNG(path.string(), rgba, 2, 2).has_value());

    const auto read = ReadRGBA8(path.string());
    ExpectTrue(read && read->pixels == image->pixels);

    std::filesystem::remove(path);
    ExpectTrue(!(ReadRGBA8(path.string())));
    ExpectTrue(!(WritePNG((path / "missing.png").string(), rgba, 2, 2)));

    // Minimal Radiance RGBE, 1x1 flat scanline: red 1, green .5, blue .25.
    const std::string    header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n";
    std::vector<uint8_t> rgbe(header.begin(), header.end());
    rgbe.insert(rgbe.end(), {128, 64, 32, 129});

    const auto yesHDR   = IsHDR(rgbe);
    const auto radiance = DecodeFloatRGBA(rgbe);
    // RGBE stores floor-quantized mantissas, so stb_image reconstructs each
    // channel at the bin centre: (mantissa + 0.5) / 256 * 2^(exp - 136). For
    // exponent 129 that is (v + 0.5) / 128 -- not the round numbers an older
    // stb returned. All three values are exact binary fractions.
    const auto expectedRadiance = std::vector<float>({
        (128.0f + 0.5f) / 128.0f, (64.0f + 0.5f) / 128.0f, (32.0f + 0.5f) / 128.0f, 1.0f});
    ExpectTrue(yesHDR && *yesHDR && radiance && radiance->pixels == expectedRadiance);

    // The codec holds no shared mutable state: encoding and decoding on two
    // threads at once cannot tear a result.
    std::atomic<bool> concurrent {true};
    const auto        work = [&] {
        for (int i = 0; i < 12; ++i) {
            const auto decodedPng = DecodeRGBA8(*png);
            const auto encoded    = EncodePNGToMemory(rgba, 2, 2);
            if (!decodedPng || !encoded || !std::ranges::equal(decodedPng->pixels, rgba)) {
                concurrent = false;
            }
        }
    };
    std::thread a(work), b(work);
    a.join();
    b.join();
    ExpectTrue(concurrent.load());
}

} // namespace ZHLN::Test
