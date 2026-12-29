// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Lighting/ReflectionInputs.hpp"
#include "Render/Renderer.hpp"

namespace ZHLN::Renderer::Passes {

auto GatherReflectionInputs(Frame& frame) noexcept -> ReflectionInputs {
    return ReflectionInputs {
        .prefiltered = Vk::ImageWrite {frame.bindings.iblPayload.prefilteredView},
        .visualSky =
            Vk::ImageWrite {
                frame.bindings.iblPayload.visualSkyView.Handle() != VK_NULL_HANDLE ? frame.bindings.iblPayload.visualSkyView :
                                                                                     frame.resources.textureManager.View(kFallbackBlackTextureIndex)
            },
        .brdfLut = Vk::ImageWrite {frame.bindings.iblPayload.brdfLutView},
        .tlas    = Vk::AsAddressWrite {.address = (frame.device.ctx.RayTracingSupported() && frame.tlasAddresses != nullptr) ? frame.tlasAddresses.Get() : 0}
    };
}

auto ReflectionVariant(Frame& frame) noexcept -> uint32_t {
    const bool rtrActive = frame.settings.rayTracing.enableReflections && frame.device.ctx.RayTracingSupported();
    return (frame.settings.post.enableSSR ? 1u : 0u) | (rtrActive ? 2u : 0u);
}

} // namespace ZHLN::Renderer::Passes
