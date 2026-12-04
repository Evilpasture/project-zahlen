// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render/passes/gbuffer/DecalPass.hpp"
#include "render/RenderFrame.hpp"
#include "render/Renderer.hpp"
#include "render/passes/gbuffer/DecalResources.hpp"
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Passes {

using DecalPushConstants = Slang::DecalPushConstants;
static_assert(GpuAbi::ScenePassPayload<DecalPushConstants>, "a pass payload that outgrew the push blob's prefix, asserted where it is declared");

void DecalPass::operator()(Vk::RasterPassContextBase& ctx) const noexcept {
    auto* const cmd = ctx.Cmd();
    if (!decals.pass.Valid() || frame.renderer.queues.Decals().empty()) {
        return;
    }

    Vk::CommandEncoder encoder(cmd);
    encoder.BindPipeline(decals.pass.Get());

    const auto invViewProj = Inverse(frame.unjitteredViewProj);

    for (const auto& decalCmd: frame.renderer.queues.Decals()) {
        const DecalPushConstants decalPC {
            .worldMatrix = decalCmd.transform,
            .clipToLocal = decalCmd.invTransform * invViewProj,
            .albedoIndex = decalCmd.albedoIndex,
            .normalIndex = decalCmd.normalIndex,
            .roughness   = decalCmd.roughness,
            .metallic    = decalCmd.metallic
        };

        encoder.BindPipeline(decals.pass.Get());
        encoder.DrawHeap<Shaders::Modules::DecalVS, Shaders::Modules::DecalPS>(36, 1, decalPC);
    }
}

} // namespace ZHLN::Renderer::Passes
