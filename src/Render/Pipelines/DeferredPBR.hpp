// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/Internal.hpp"
#include <Zahlen/Render/GraphicsSettings.hpp>
#include <Render/Render.hpp>
#include <Zahlen/Render/View.hpp>

namespace ZHLN::Renderer::Pipelines {

struct DeferredPBR {
    static void Execute(Context::Impl& impl, VkCommandBuffer cmd, const SceneView& view, const GraphicsSettings& settings) noexcept;
};

} // namespace ZHLN::Renderer::Pipelines
