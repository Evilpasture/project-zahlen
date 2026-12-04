// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "render/DrawCommands.hpp"
#include "vulkan/Rendering.hpp"
#include <cstdint>

namespace ZHLN::Renderer {

template <VkImageLayout ColorL, VkImageLayout DepthL>
struct SceneDrawResources {
    Vk::TypedImage<ColorL> sceneColor;
    Vk::TypedImage<ColorL> velocity;
    Vk::TypedImage<ColorL> normRough;
    Vk::TypedImage<ColorL> bakedMask;
    Vk::TypedImage<DepthL> depth;
};

struct GroupRange {
    const NativeMaterial* material;
    uint32_t              start;
    uint32_t              count;
    bool                  doubleSided;
};

struct CsgResources {
    Vk::Pipeline write;
    Vk::Pipeline difference;
    Vk::Pipeline intersection;
};

struct MeshParticlePipelines {
    Vk::Pipeline render;
    Vk::Pipeline shadow;
};

} // namespace ZHLN::Renderer
