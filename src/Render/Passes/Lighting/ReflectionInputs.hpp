// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/Frame.hpp"
#include "Vulkan/Rendering.hpp"
namespace ZHLN::Renderer::Passes {

struct ReflectionInputs {
    Vk::ImageWrite     prefiltered;
    Vk::ImageWrite     visualSky;
    Vk::ImageWrite     brdfLut;
    Vk::AsAddressWrite tlas {};
};

[[nodiscard]] auto GatherReflectionInputs(Frame& frame) noexcept -> ReflectionInputs;

[[nodiscard]] auto ReflectionVariant(Frame& frame) noexcept -> uint32_t;

} // namespace ZHLN::Renderer::Passes
