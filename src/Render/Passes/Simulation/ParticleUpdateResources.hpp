// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"

namespace ZHLN::Renderer {

struct ParticleUpdateResources {
    Vk::DynamicComputePass particles {};
    Vk::DynamicComputePass mesh {};
};

} // namespace ZHLN::Renderer
