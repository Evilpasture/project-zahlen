// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <Zahlen/Math/Vec3.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include "Vulkan/Header.hpp"

#include "Vulkan/Rendering.hpp"
#include "Render/Features/ShadowAtlas.hpp"
#include <Zahlen/Math/Camera.hpp>
#include <Core/Error.hpp>
#include <Render/Context.hpp>
#include <cstdint>
#include <expected>

namespace ZHLN::Renderer {

struct Device;
struct SceneBindings;

class Shadow {
  public:
    static constexpr uint32_t kCascadeViewMask      = 0x0F;
    static constexpr float    kShadowClearDepth     = 1.0f;
    // Fraction of each cascade's depth span blended into the next cascade;
    // must match kCascadeBlendFraction in resources/shaders/sun_shadow_mask.slang.
    static constexpr float    kCascadeBlendFraction = 0.15f;

    static constexpr uint32_t kAtlasInstancesPerLight = 512;

    Shadow()                                     = default;
    ~Shadow()                                    = default;
    Shadow(const Shadow&)                = delete;
    auto operator=(const Shadow&) -> Shadow& = delete;
    Shadow(Shadow&&) noexcept            = delete;
    auto operator=(Shadow&&) noexcept -> Shadow& = delete;

    [[nodiscard]] auto InitResources(Vk::Allocator& allocator) -> std::expected<void, ErrorCode>;
    void DestroyResources(Vk::Allocator& allocator) noexcept;

    [[nodiscard]] auto CompileCascadePipelines(
        Device& deviceRef, SceneBindings& bindingsRef, VkDevice device, const Vk::ShaderDesc& vert, const Vk::ShaderDesc& frag
    ) -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto CompileAtlasPipeline(
        Device& deviceRef, SceneBindings& bindingsRef, VkDevice device, const Vk::ShaderDesc& vert, const Vk::ShaderDesc& frag
    ) -> std::expected<void, ErrorCode>;

    [[nodiscard]] auto CascadePipeline() const noexcept -> VkPipeline;
    [[nodiscard]] auto CascadeMeshPipeline() const noexcept -> VkPipeline;
    [[nodiscard]] auto AtlasPipeline() const noexcept -> VkPipeline;

    [[nodiscard]] auto IndirectCommands(uint32_t frameIndex) noexcept -> Vk::TypedBuffer<VkDrawIndirectCommand>&;
    [[nodiscard]] auto IndirectCommands(uint32_t frameIndex) const noexcept -> const Vk::TypedBuffer<VkDrawIndirectCommand>&;

    [[nodiscard]] static auto ComputeCascadeLightSpaceMatrix(
        const Camera&     cam,
        const Mat4x4& lightView,
        const FVec3&  sunDir,
        float             nearDist,
        float             farDist,
        float             aspect,
        float             tanHalfFov,
        uint32_t          shadowResolution
    ) noexcept -> Mat4x4;

  private:
    Vk::TypedPipeline<0, true> _cascadePipeline;
    Vk::TypedPipeline<0, true> _atlasPipeline;
    Vk::TypedPipeline<0, true> _cascadeMeshPipeline;

    PerFrame<Vk::TypedBuffer<VkDrawIndirectCommand>> _indirectCommands;
};

}
