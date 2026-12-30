// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Lighting/ReflectionInputs.hpp"
#include "Render/Renderer.hpp"

namespace ZHLN::Renderer::Passes {

auto GatherReflectionInputs(
    const Vk::ImageView& prefiltered, const Vk::ImageView& visualSky, const Vk::ImageView& brdfLut, const Vk::ImageView& fallbackBlack,
    VkDeviceAddress tlasAddress
) noexcept -> ReflectionInputs {
    return ReflectionInputs {
        .prefiltered = Vk::ImageWrite {prefiltered},
        .visualSky   = Vk::ImageWrite {visualSky.Handle() != VK_NULL_HANDLE ? visualSky : fallbackBlack},
        .brdfLut     = Vk::ImageWrite {brdfLut},
        .tlas        = Vk::AsAddressWrite {.address = tlasAddress},
    };
}

auto ReflectionVariant(bool enableSSR, bool enableReflections, bool rayTracingSupported) noexcept -> uint32_t {
    const bool rtrActive = enableReflections && rayTracingSupported;
    return (enableSSR ? 1u : 0u) | (rtrActive ? 2u : 0u);
}

} // namespace ZHLN::Renderer::Passes
