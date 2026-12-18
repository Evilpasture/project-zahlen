// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Render/TargetTags.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct Frame;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct Bloom:
    Vk::RenderPass<
        "BloomKawase",
        Vk::ComputeRead<Res_HdrSceneColor>,
        Vk::ComputeWrite<Res_BloomThresh>,
        Vk::ComputeWrite<Res_BloomDown1>,
        Vk::ComputeWrite<Res_BloomDown2>,
        Vk::ComputeWrite<Res_BloomDown3>,
        Vk::ComputeWrite<Res_BloomUp2>,
        Vk::ComputeWrite<Res_BloomUp1>,
        Vk::ComputeWrite<Res_BloomFinal>> {
    Frame& frame;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
