// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Graph/RenderPassDecl.hpp"

namespace ZHLN::Renderer {
struct ParticleUpdateResources;
class DrawQueueManager;
} // namespace ZHLN::Renderer

namespace ZHLN::Renderer::Passes {

struct MeshParticleUpdate: Vk::RenderPass<"MeshParticleUpdate"> {
    const ParticleUpdateResources& particles;
    const DrawQueueManager& queues;
    float                          dt;

    void operator()(VkCommandBuffer cmd) const noexcept;
};

} // namespace ZHLN::Renderer::Passes
