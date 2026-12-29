// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/Forward/TranslucentPre.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/SceneDraw.hpp"
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Passes {

void TranslucentPre::operator()(Vk::RasterPassContextBase& pass) const noexcept {
    // The graph opened rendering on the declared translucent targets with the
    // load op the state table chose -- CLEAR, because nothing has written them
    // yet this frame -- and with the clear values from ClearColorOf<Tag> for
    // each one. This pass states its viewport and draws.
    pass.StateViewport(frame.viewport);

    Vk::CommandEncoder encoder(pass.Cmd());

    for (size_t i = 0; i < frame.execution.queues.Draws().size(); ++i) {
        const auto& drawCmd = frame.execution.queues.Draws()[i];
        if (!IsForwardOnly(drawCmd.instanceData.flags) || drawCmd.prePassMaterial == nullptr || drawCmd.prePassMaterial->pipeline == VK_NULL_HANDLE) {
            continue;
        }
        const ObjectConstants push = {.instanceId = static_cast<uint32_t>(i), .isShadowPass = 0};

        SubmitDrawInstanced(encoder, drawCmd, static_cast<uint32_t>(i), push, frame.meshShading, drawCmd.prePassMaterial->pipeline);
    }
}

} // namespace ZHLN::Renderer::Passes
