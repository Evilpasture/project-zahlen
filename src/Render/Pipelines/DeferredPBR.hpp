// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Zahlen/Render/View.hpp>
#include <Vulkan/Header.hpp>

namespace ZHLN::Renderer {

struct FrameExecution;
struct FeatureBank;

} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Pipelines {

struct DeferredPBR {
    static void Execute(FrameExecution& execution, FeatureBank& features, VkCommandBuffer cmd, const SceneView& view, const GraphicsSettings& settings) noexcept;
};

} // namespace ZHLN::Renderer::Pipelines
