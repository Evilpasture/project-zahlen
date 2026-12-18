// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include "Vulkan/Pipeline/FullscreenPass.hpp"

namespace ZHLN::Renderer {

using LightingLayout = Vk::ReflectedLayout;
using BlitLayout     = Vk::ReflectedLayout;

// Everything that runs after the scene is lit: the tonemap chain's producers
// (threshold and the down/up Kawase pyramid), plus the two fullscreen passes
// and the LTC lookup-table views.
struct PostProcessResources {
    Vk::FullscreenPass<LightingLayout> lighting;
    Vk::FullscreenPass<BlitLayout>     blit;

    Vk::BoundComputePass<Vk::DynamicComputePass> bloomThreshold;
    Vk::BoundComputePass<Vk::DynamicComputePass> bloomDown;
    Vk::BoundComputePass<Vk::DynamicComputePass> bloomUp;

    Vk::ImageView ltcMat;
    Vk::ImageView ltcAmp;
};

} // namespace ZHLN::Renderer
