// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Pipelines/DeferredPBR.hpp"
#include "Render/Internal.hpp"

namespace ZHLN::Renderer::Pipelines {

void DeferredPBR::Execute(Context::Impl& impl, VkCommandBuffer cmd, const SceneView& view, const GraphicsSettings& settings) noexcept {
    impl.PrepareSceneFrame(cmd, view);

    impl.RecordSceneFrame({cmd}, view, settings);
}

} // namespace ZHLN::Renderer::Pipelines
