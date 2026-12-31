// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Vulkan/Header.hpp"

#include "Vulkan/Rendering.hpp"
#include "Vulkan/Diagnostics/GPUProfiler.hpp"
#include <Zahlen/Render/Types.hpp>
#include <cstdint>

namespace ZHLN::Renderer {

inline constexpr uint32_t kGpuCullingSentinel        = 0xFFFFFFFF;
inline constexpr Color4   kClearColorNormalRoughness = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};

inline constexpr uint32_t kParallelChunkSize = 256;

inline constexpr uint32_t kSceneStaticResourceSlots = 16;
inline constexpr uint32_t kSceneStaticSamplerSlots  = 16;
static_assert(kSceneStaticSamplerSlots >= 3 + kMaterialSamplerVariantCount);
inline constexpr uint32_t kFrameTransientResourceSlots     = 4096;
inline constexpr uint32_t kImmediateTransientResourceSlots = 64;
inline constexpr uint32_t kPassStaticSamplerSlots          = 64;

inline constexpr Color4 kClearColorScene      = {.r = 0.08f, .g = 0.09f, .b = 0.12f, .a = 1.0f};
inline constexpr Color4 kClearColorVelocity   = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};
// Zero = "no bake owns this pixel" (G-buffer bits only where a lightmap/leaf
// cube supplied ambient; the direct bit only from a lightmap).
inline constexpr Color4 kClearColorBakedMask  = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};
inline constexpr Color4 kClearColorEmissive   = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};
inline constexpr Color4 kClearColorClearcoat  = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};
inline constexpr Color4 kClearColorAnisotropy = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 1.0f};
inline constexpr Color4 kClearColorSheen      = {.r = 0.0f, .g = 0.0f, .b = 0.0f, .a = 0.0f};
inline constexpr float  kClearDepthValue      = 1.0f;

inline constexpr VkShaderStageFlags kCommonStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

inline constexpr uint32_t kGpuCullingMaxInstances        = 8192;
inline constexpr uint32_t kGpuCullingMaxBatches          = 256;
inline constexpr uint32_t kGpuCullingMaxVisibleInstances = kGpuCullingMaxInstances * kGpuCullingMaxBatches;

inline constexpr uint32_t kMaxSceneLights = 4096;

enum class Stage : uint8_t {
    MainPass1,
    SkyboxGBuffer,
    HiZGenerate,
    ClusterCulling,
    MainPass2,
    MainShadow,
    ParticleUpdate,
    MeshParticleUpdate,
    VolumetricClear,
    VolumetricFogInject,
    VolumetricLightInject,
    VolumetricIntegrate,
    Lighting,
    Reflection,
    TransPrePass,
    TransReflection,
    Forward,
    BloomKawase,
    DecalPass,
    FXAA,
    SmaaEdge,
    SmaaWeight,
    SmaaBlend,
    Blit,
    Viewmodel,

    // Enum names must match RenderPass<"Name"> for GPUProfiler lookup (<= 64 stages):
    // a missing entry is silently untimed (no query, no row, no gpu_total_ms).
    OpaqueSceneCopy,
    LightingMip,
    GTAO,
    SunShadowMask,
    RcgiCascade,
    RtgiComposite,
    AoDepthGenerate,
};

using FrameProfiler = Profiler::GPUProfiler<Stage>;

namespace Diag {
[[nodiscard]] bool DisableGpuCulling() noexcept;
[[nodiscard]] bool ForkSequentialForced() noexcept;
} // namespace Diag

} // namespace ZHLN::Renderer
