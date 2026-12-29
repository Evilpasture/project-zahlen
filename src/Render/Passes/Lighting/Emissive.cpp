// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Lighting/Emissive.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/SceneDraw.hpp"
#include "Render/Passes/Forward/Resources.hpp"
#include <ShaderBindings.hpp>
#include <cstddef>
#include <cstdint>

namespace ZHLN::Renderer::Passes {

void Emissive::operator()(Vk::RasterPassContextBase& pass) const noexcept {
    if (!forward.emissive.Valid()) {
        return;
    }

    // The graph opened rendering on ColorWriteRGB<Res_LightingGI> +
    // DepthStencilWrite<Res_Depth> with loads from the state table; this pass
    // only states its viewport and draws what has deferred emission.
    pass.StateViewport(frame.viewport);

    auto&              ctx = frame;
    Vk::CommandEncoder encoder(pass.Cmd());
    {
        for (size_t i = 0; i < ctx.execution.queues.Draws().size(); ++i) {
            const auto& drawCmd = ctx.execution.queues.Draws()[i];
            if (!HasDeferredEmission(drawCmd.instanceData.flags) || drawCmd.material == nullptr) {
                continue;
            }

            SubmitDrawInstanced(
                encoder, drawCmd, static_cast<uint32_t>(i), ObjectConstants {.instanceId = static_cast<uint32_t>(i), .isShadowPass = 0}, ctx.meshShading,
                forward.emissive.Get()
            );
        }
    }
}

} // namespace ZHLN::Renderer::Passes
