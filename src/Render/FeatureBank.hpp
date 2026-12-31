// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "Render/ComputePassResources.hpp"
#include "Render/Constants.hpp"
#include "Render/Features/Shadow.hpp"
#include "Render/Features/ShadowAtlas.hpp"
#include "Render/Features/TransientDraw.hpp"
#include "Render/Material.hpp"
#include "Render/Features/VolumetricFogSystem.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/GPULayout.hpp"
#include "Render/Passes/AA/Resources.hpp"
#include "Render/Passes/Culling/Resources.hpp"
#include "Render/Passes/Forward/Resources.hpp"
#include "Render/Passes/GBuffer/DecalResources.hpp"
#include "Render/Passes/Lighting/Resources.hpp"
#include "Render/Passes/PostProcess/Resources.hpp"
#include "Render/Passes/SceneDrawResources.hpp"
#include "Render/Passes/Simulation/ParticleUpdateResources.hpp"
#include "Render/Pipelines/Reflection.hpp"
#include "Render/TargetManager.hpp"
#include "Render/UI/UI.hpp"
#include "Vulkan/Rendering.hpp"
#include <ShaderBindings.hpp>
#include <Zahlen/Core/Defer.hpp>
#include <Core/ErrorCode.hpp>
#include <Zahlen/Math/Angles.hpp>
#include <cstdint>
#include <expected>

namespace ZHLN::Renderer {

class PipelineCompiler;

// Solid material used by immediate debug triangles, created once at init.
[[nodiscard]] inline auto InitDebugMaterialDesc() noexcept -> MaterialBuildDesc {
    return MaterialBuildDesc::Transparent({1.0f, 1.0f, 1.0f, 1.0f}, 0.1f, true);
}

struct FeatureBank {
    Device&            device;
    Vk::HeapManager&   heaps;
    SceneBindings&     bindings;
    ResourceStore&     resources;
    PresentationState& presentation;
    FrameExecution&    frame;
    PipelineCompiler&  compiler;

    static constexpr uint32_t SHADOW_RES   = TargetManager::kShadowResolution;
    static constexpr uint32_t NUM_CASCADES = TargetManager::kCascades;

    Shadow              shadows;
    ShadowAtlas         shadowAtlas;
    VolumetricFogSystem fog;
    LightingResources lighting;
    PostProcessResources  post;
    Pipelines::Reflection reflectionPipeline;
    AntiAliasingResources antiAliasing;
    CullingResources      culling;
    CsgResources          csg;
    MeshParticlePipelines meshParticles;
    ParticleUpdateResources particleUpdate;
    DecalResources          decals;
    ForwardResources        forward;
    ComputePassResources    compute;
    UI                      uiRenderer;
    TransientDraws          transientDraws;
    // The unlit solid material immediate triangles draw with, created once at init.
    Material                debugMaterial {};

    Vk::TypedBuffer<ClusterBounds> clusterBoundsBuffer;

    float                            lastAspectRatio = 0.0f;
    DegF                             lastFov {0.0f};
    float                            lastNearZ = 0.0f;
    float                            lastFarZ  = 0.0f;
    Slang::ClusterBoundsPushConstants clusterBoundsPush {};
    bool                             clusterBoundsValid = false;

    FeatureBank(
        Device& deviceRef, Vk::HeapManager& heapsRef, SceneBindings& bindingsRef, ResourceStore& resourcesRef, PresentationState& presentationRef, FrameExecution& frameRef,
        PipelineCompiler& compilerRef
    ) noexcept:
        device(deviceRef),
        heaps(heapsRef),
        bindings(bindingsRef),
        resources(resourcesRef),
        presentation(presentationRef),
        frame(frameRef),
        compiler(compilerRef),
        uiRenderer(deviceRef, heapsRef, bindingsRef, resourcesRef.textureManager) {
    }

    [[nodiscard]] std::expected<void, ErrorCode> InitPostProcessing();
    [[nodiscard]] std::expected<void, ErrorCode> InitShadowResources();
    [[nodiscard]] std::expected<void, ErrorCode> InitCullingResources();
    [[nodiscard]] std::expected<void, ErrorCode> InitLightingLUTs();
    void                                         InitPassSamplerDescriptors() noexcept;
    [[nodiscard]] std::expected<void, ErrorCode> SetupUI();

    [[nodiscard]] std::expected<void, ErrorCode> BuildEmissivePipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildForwardCapturePipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildParticlePipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildMeshParticlePipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildSkinningPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildLinePipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildDecalPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> InitCSGPipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildHangGpuPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildHiZPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildSMAAPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildLightingPipeline();
    [[nodiscard]] std::expected<void, ErrorCode> BuildReflectionPipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildSpecializedLightingPipelines();
    [[nodiscard]] std::expected<void, ErrorCode> BuildLightingResources();
    [[nodiscard]] std::expected<void, ErrorCode> BuildPostProcessResources();
    [[nodiscard]] std::expected<void, ErrorCode> BuildForwardResolveResources();
    [[nodiscard]] std::expected<void, ErrorCode> BakeSMAALUTs();
    [[nodiscard]] std::expected<void, ErrorCode> EnsureForwardOITBuffers(VkExtent2D ext);

    void Release() noexcept;
};

template <typename Element = void, typename... Args>
[[nodiscard]] auto CreatePerFrame(Vk::Allocator& alloc, const Args&... args) -> std::expected<PerFrame<Vk::TypedBuffer<Element>>, ErrorCode> {
    PerFrame<Vk::TypedBuffer<Element>> resources;
    defer _([&] {
        for (auto& resource: resources) {
            alloc.DestroyBuffer(resource);
        }
    });
    for (auto& resource: resources) {
        auto created = Vk::TypedBuffer<Element>::Create(alloc, args...);
        if (!created) {
            return std::unexpected(created.error());
        }
        resource = std::move(*created);
    }
    return std::expected<PerFrame<Vk::TypedBuffer<Element>>, ErrorCode> {std::move(resources)};
}

} // namespace ZHLN::Renderer
