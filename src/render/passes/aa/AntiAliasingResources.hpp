// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/Rendering.hpp"
#include "vulkan/pipeline/FullscreenPass.hpp"

namespace ZHLN::Renderer {

using FXAALayout       = Vk::ReflectedLayout;
using SMAAEdgeLayout   = Vk::ReflectedLayout;
using SMAAWeightLayout = Vk::ReflectedLayout;
using SMAABlendLayout  = Vk::ReflectedLayout;

struct AntiAliasingResources {
    Vk::FullscreenPass<FXAALayout>       fxaa;
    Vk::FullscreenPass<SMAAEdgeLayout>   smaaEdge;
    Vk::FullscreenPass<SMAAWeightLayout> smaaWeight;
    Vk::FullscreenPass<SMAABlendLayout>  smaaBlend;

    // SMAA's area and search lookup tables are generated on the GPU at startup;
    // the weight pass is the only reader, so they live with it rather than in a
    // post-process object two domains away.
    uint32_t smaaAreaTexIdx   = 0;
    uint32_t smaaSearchTexIdx = 0;
};

} // namespace ZHLN::Renderer
