// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Core/FixedArray.hpp>
#include <Zahlen/Core/Optional.hpp>

#include <array>
#include <span>
#include <cstdint>
#include <vector>

namespace ZHLN {

// A single compact emitter separated during asset preparation. `irradiance`
// is its RGB hemispherical irradiance divided by pi: the old analytic diffuse
// term was irradiance * max(dot(N, direction), 0). A directional LightComponent
// therefore uses color = pi * irradiance and is scaled by ambientExposure at
// shading time. `diffuseSH` is the exact cosine-convolved, /pi SH of the
// CONDITIONED (sunless) panorama, in the shader's basis/order.
struct EnvironmentSun {
    FixedArray<float, 3>                  direction {};
    FixedArray<float, 3>                  irradiance {};
    FixedArray<FixedArray<float, 3>, 9>   diffuseSH {};
};

// Owned, top-down, linear RGBA float pixels. The original `rgba` is always
// preserved for the visible sky. When a sun is extracted, `lightingRgba`
// contains a locally inpainted, sunless panorama used for both diffuse SH and
// specular IBL. Empty lightingRgba means the original serves both purposes.
// An environment without an extracted sun keeps the zeroed `sun` value and
// hasSun == false: zero irradiance on every channel. Decoding and conditioning
// source images belong to the cooker/host, not core.
struct EnvironmentImage {
    uint32_t           width       = 0;
    uint32_t           height      = 0;
    std::vector<float> rgba;
    std::vector<float> lightingRgba;
    EnvironmentSun     sun {};
    bool               hasSun = false;
    // Optional. When zero, RenderContext hashes both panoramas and SH before
    // baking IBL. Supplied hashes must cover all prepared lighting data.
    uint64_t           contentHash = 0;
};

// Borrowed linear RGBA pixels from AssetLibrary's cache. The view remains
// valid until ClearCache or the engine's destruction; never hold it across
// either operation (or concurrently with a cache clear). The sun is a
// borrow of the cache-owned record, not a copy.
struct EnvironmentImageView {
    std::span<const float> rgba {};
    std::span<const float> lightingRgba {};
    Optional<const EnvironmentSun&> sun {};
    uint32_t               width       = 0;
    uint32_t               height      = 0;
    uint64_t               contentHash = 0;
};

} // namespace ZHLN
