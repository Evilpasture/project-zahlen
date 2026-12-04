// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "vulkan/VulkanHeader.hpp"

#include "vulkan/Rendering.hpp"
#include "vulkan/diagnostics/GpuProfiler.hpp"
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
// Zero is "no bake owns this pixel": the G-buffer sets a bit only where a VRAD
// lightmap -- or the leaf ambient cube standing in for one on a prop -- already
// supplied the ambient, and only a lightmap sets the direct-light bit
// (Res_BakedMask). Clearing an R8_UINT attachment with a zero Color4 is exact:
// the bit pattern is 0 whichever member of the clear-value union reads it.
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

    // Every pass the graph names must appear here or it is never timed.
    // WriteScopeStart resolves the pass name with Reflect::StringToEnum<Stage>
    // and writes no timestamp when the lookup fails, so a pass missing from this
    // enum runs with no query, no row, and no entry in gpu_total_ms -- silently,
    // because "the pass is not profiled" and "the pass did not run" are the same
    // absence. These twelve were in that state; the ray-traced lighting stack is
    // most of the GPU's work on this class of hardware and none of it was
    // visible. Stage count must stay <= 64 (see GpuProfiler).
    //
    // The templated pass families (FullscreenPass, ComputePass) now assert
    // this lookup at compile time, through Passes::Detail::kNameProfilesAsStage,
    // so renaming an instantiation fails the build instead of silently dropping
    // its timing row. Hand-written passes still rely on this list being kept
    // current by hand.
    OpaqueSceneCopy,
    LightingMip,
    GTAO,
    // The sun shadow mask prepass: Cascade PCSS plus the contact ray, once per
    // pixel, in compute. Owned by the lighting stack, timed like every other
    // dispatch in it.
    SunShadowMask,
    RcgiCascade,
    RtgiComposite,
    AoDepthGenerate,
};

using FrameProfiler = Profiler::GpuProfiler<Stage>;

namespace Diag {
[[nodiscard]] bool DisableGpuCulling() noexcept;
[[nodiscard]] bool ForkSequentialForced() noexcept;
} // namespace Diag

} // namespace ZHLN::Renderer
