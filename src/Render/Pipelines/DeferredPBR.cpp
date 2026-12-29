// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Pipelines/DeferredPBR.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/FrameExecution.hpp"

namespace ZHLN::Renderer::Pipelines {

void DeferredPBR::Execute(FrameExecution& execution, FeatureBank& features, VkCommandBuffer cmd, const SceneView& view, const GraphicsSettings& settings) noexcept {
    execution.PrepareSceneFrame(features, cmd, view);

    execution.RecordSceneFrame(features, {cmd}, view, settings);
}

} // namespace ZHLN::Renderer::Pipelines
