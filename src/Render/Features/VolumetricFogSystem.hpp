// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Pipeline/ComputePass.hpp"
#include <Core/Error.hpp>
#include <Render/Context.hpp>
#include <expected>

namespace ZHLN::Renderer {

using VolumetricClearLayout       = Vk::ReflectedLayout;
using VolumetricFogInjectLayout   = Vk::ReflectedLayout;
using VolumetricLightInjectLayout = Vk::ReflectedLayout;
using VolumetricIntegrationLayout = Vk::ReflectedLayout;

class VolumetricFogSystem {
  public:
    VolumetricFogSystem()                                                  = default;
    ~VolumetricFogSystem()                                                 = default;
    VolumetricFogSystem(const VolumetricFogSystem&)                        = delete;
    auto operator=(const VolumetricFogSystem&) -> VolumetricFogSystem&     = delete;
    VolumetricFogSystem(VolumetricFogSystem&&) noexcept                    = delete;
    auto operator=(VolumetricFogSystem&&) noexcept -> VolumetricFogSystem& = delete;
    // TODO(Evilpasture): decouple from impl
    [[nodiscard]] auto Build(Context::Impl& impl) -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto InitializeNoise(Context::Impl& impl) -> std::expected<void, ErrorCode>;
    void               DestroyNoise(Vk::Allocator& allocator) noexcept;

    void InitSamplers(Context::Impl& impl) noexcept;

    [[nodiscard]] auto Clear() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricClearLayout>&;
    [[nodiscard]] auto FogInject() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricFogInjectLayout>&;
    [[nodiscard]] auto LightInject() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricLightInjectLayout>&;
    [[nodiscard]] auto Integrate() noexcept -> Vk::FixedDoubleBufferedComputePass<VolumetricIntegrationLayout>&;

    [[nodiscard]] auto NoiseWrite() const noexcept -> Vk::ImageWrite;

    [[nodiscard]] auto VoxelDispatchExtent() const noexcept -> VkExtent3D;

  private:
    Vk::FixedDoubleBufferedComputePass<VolumetricClearLayout>       _clear;
    Vk::FixedDoubleBufferedComputePass<VolumetricFogInjectLayout>   _fogInject;
    Vk::FixedDoubleBufferedComputePass<VolumetricLightInjectLayout> _lightInject;
    Vk::FixedDoubleBufferedComputePass<VolumetricIntegrationLayout> _integrate;

    Vk::Image     _noiseImage;
    Vk::ImageView _noiseView;
};

} // namespace ZHLN::Renderer
