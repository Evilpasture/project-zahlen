// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Passes/GBuffer/Viewmodel.hpp"
#include "Render/Renderer.hpp"
#include "Render/Passes/SceneDraw.hpp"
#include <ShaderBindings.hpp>

namespace ZHLN::Renderer::Passes {

void Viewmodel::operator()(Vk::RasterPassContextBase& pass) const noexcept {
    using enum DrawFlags;
    const auto& draws = frame.execution.queues.Draws();
    if (!std::ranges::any_of(draws, [](const auto& drawCmd) { return (drawCmd.flags & DrawFlags::Viewmodel) != None && !IsForwardOnly(drawCmd.instanceData.flags); })) {
        return;
    }

    // The graph opened rendering on the declared G-buffer targets with loads
    // from the state table; this pass only states its viewport and draws the
    // viewmodel subset.
    pass.StateViewport(frame.viewport);

    Vk::CommandEncoder encoder(pass.Cmd());

    for (size_t i = 0; i < frame.execution.queues.Draws().size(); ++i) {
        const auto& drawCmd = frame.execution.queues.Draws()[i];

        if ((drawCmd.flags & DrawFlags::Viewmodel) == None || IsForwardOnly(drawCmd.instanceData.flags) || drawCmd.material->pipeline == VK_NULL_HANDLE) {
            continue;
        }

        const ObjectConstants push = {.instanceId = static_cast<uint32_t>(i), .isShadowPass = 0};
        SubmitDrawInstanced(encoder, drawCmd, static_cast<uint32_t>(i), push, frame.meshShading);
    }
}

} // namespace ZHLN::Renderer::Passes
