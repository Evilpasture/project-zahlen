// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Pipelines/DeferredPBR.hpp"
#include "Render/Frame.hpp"

namespace ZHLN::Renderer::Pipelines {

void DeferredPBR::Execute(Frame& frame, VkCommandBuffer cmd, const SceneView& view, const GraphicsSettings& settings) noexcept {
    frame.execution.PrepareSceneFrame(frame, cmd, view);

    frame.execution.RecordSceneFrame(frame, {cmd}, view, settings);
}

} // namespace ZHLN::Renderer::Pipelines
