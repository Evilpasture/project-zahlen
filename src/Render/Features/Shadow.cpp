// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Features/Shadow.hpp"
#include <Zahlen/Math/Vec3.hpp>
#include "Render/Constants.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/SceneHeapLayout.hpp"
#include <ShaderBindings.hpp>
#include <Core/EngineLog.hpp>
#include <Zahlen/Math/Matrix.hpp>
#include <algorithm>
#include <cmath>
#include <Core/ErrorCode.hpp>
#include <utility>

namespace ZHLN::Renderer {

auto Shadow::InitResources(Vk::Allocator& allocator) -> std::expected<void, ErrorCode> {
    // Cascades and atlas lights each get their own run of indirect commands in one
    // per-frame buffer, addressed by element index.
    constexpr uint32_t kCommandCount = kGpuCullingMaxInstances + ShadowAtlas::kMaxLights * kAtlasInstancesPerLight;
    return CreatePerFrame<VkDrawIndirectCommand>(allocator, kCommandCount, Vk::BufferUsage::Indirect, Vk::MemoryUsage::CPUToGPU)
        .transform([this, &allocator](auto&& buffers) -> void {
            DestroyResources(allocator);
            _indirectCommands = std::forward<decltype(buffers)>(buffers);
        });
}

void Shadow::DestroyResources(Vk::Allocator& allocator) noexcept {
    for (auto& buffer: _indirectCommands) {
        allocator.DestroyBuffer(buffer);
    }
}

auto Shadow::CascadePipeline() const noexcept -> VkPipeline {
    return _cascadePipeline.Get();
}

auto Shadow::CascadeMeshPipeline() const noexcept -> VkPipeline {
    return _cascadeMeshPipeline.Get();
}

auto Shadow::AtlasPipeline() const noexcept -> VkPipeline {
    return _atlasPipeline.Get();
}

auto Shadow::IndirectCommands(uint32_t frameIndex) noexcept -> Vk::TypedBuffer<VkDrawIndirectCommand>& {
    return _indirectCommands[frameIndex];
}

auto Shadow::IndirectCommands(uint32_t frameIndex) const noexcept -> const Vk::TypedBuffer<VkDrawIndirectCommand>& {
    return _indirectCommands[frameIndex];
}

auto Shadow::CompileCascadePipelines(Device& deviceRef, SceneBindings& bindingsRef, VkDevice device, const Vk::ShaderDesc& vert, const Vk::ShaderDesc& frag)
    -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::BasicTask, Shaders::Modules::BasicMeshShadow, Shaders::Modules::ShadowPS>(),
        "Shadow cascade mesh shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    return Vk::ShaderStagesView::Create(vert, frag)
        .transform_error([](auto err) -> ErrorCode { return err; })
        .and_then([this, &deviceRef, &bindingsRef, device](auto&& shaders) -> std::expected<void, ErrorCode> {
            Vk::HeapMappingArena mappingArena {bindingsRef.heapManager};
            const auto*           sceneMappings = mappingArena.Map(bindingsRef.sceneHeapMappings);
            return Vk::PipelineBuilder {}
                .Shaders(shaders)
                .HeapMappings(sceneMappings, sceneMappings)
                .DepthOnly()
                .DepthFormat(VK_FORMAT_D32_SFLOAT)
                .ViewMask(kCascadeViewMask)
                .CullNone()
                .Binaries(&deviceRef.pipelineBinaries)
                .Build(device)
                .transform_error([](auto) -> ErrorCode { return Vk::PipelineBuilderError::PipelineCreationFailed; })
                .transform([this](auto&& pipeline) -> auto { _cascadePipeline = std::forward<decltype(pipeline)>(pipeline); });
        })
        .and_then([this, &deviceRef, &bindingsRef, device]() -> std::expected<void, ErrorCode> {
            const bool multiviewMesh = deviceRef.ctx.HasFeature<VkPhysicalDeviceMeshShaderFeaturesEXT>([](const VkPhysicalDeviceMeshShaderFeaturesEXT& f) -> bool {
                return f.multiviewMeshShader == VK_TRUE;
            });
            if (!deviceRef.ctx.MeshShadersSupported() || !multiviewMesh) {
                return {};
            }

            auto shaders = Vk::ShaderStagesView::CreateMesh<
                Shaders::Modules::BasicTask, Shaders::Modules::BasicMeshShadow, Shaders::Modules::ShadowPS
            >();
            if (!shaders) {
                kLog.Warn("Shadow mesh-stage creation failed; cascades keep the vertex pipeline.");
                return {};
            }

            Vk::HeapMappingArena mappingArena {bindingsRef.heapManager};
            const auto*           sceneMappings = mappingArena.Map(bindingsRef.sceneHeapMappings);
            auto pipeline = Vk::PipelineBuilder {}
                                .Shaders(*shaders)
                                .HeapMappings(sceneMappings, sceneMappings)
                                .DepthOnly()
                                .DepthFormat(VK_FORMAT_D32_SFLOAT)
                                .ViewMask(kCascadeViewMask)
                                .CullNone()
                                .Binaries(&deviceRef.pipelineBinaries)
                                .Build(device);
            if (!pipeline) {
                kLog.Warn("Shadow mesh pipeline creation failed; cascades keep the vertex pipeline.");
                return {};
            }
            _cascadeMeshPipeline = std::move(*pipeline);
            return {};
        });
}

auto Shadow::CompileAtlasPipeline(Device& deviceRef, SceneBindings& bindingsRef, VkDevice device, const Vk::ShaderDesc& vert, const Vk::ShaderDesc& frag)
    -> std::expected<void, ErrorCode> {
    return Vk::ShaderStagesView::Create(vert, frag)
        .transform_error([](auto err) -> ErrorCode { return err; })
        .and_then([this, &deviceRef, &bindingsRef, device](auto&& shaders) -> std::expected<void, ErrorCode> {
            Vk::HeapMappingArena mappingArena {bindingsRef.heapManager};
            const auto*           sceneMappings = mappingArena.Map(bindingsRef.sceneHeapMappings);
            return Vk::PipelineBuilder {}
                .Shaders(shaders)
                .HeapMappings(sceneMappings, sceneMappings)
                .DepthOnly()
                .DepthFormat(VK_FORMAT_D32_SFLOAT)
                .CullNone()
                .Binaries(&deviceRef.pipelineBinaries)
                .Build(device)
                .transform_error([](auto) -> ErrorCode { return Vk::PipelineBuilderError::PipelineCreationFailed; })
                .transform([this](auto&& pipeline) -> auto { _atlasPipeline = std::forward<decltype(pipeline)>(pipeline); });
        });
}

auto Shadow::ComputeCascadeLightSpaceMatrix(
    const Camera& cam,
    const Mat4x4& lightView,
    const FVec3&  sunDir,
    float         nearDist,
    float         farDist,
    float         aspect,
    float         tanHalfFov,
    uint32_t      shadowResolution
) noexcept -> Mat4x4 {
    const float safeRes   = static_cast<float>(std::max(shadowResolution, 1u));
    const float safeNear  = std::max(nearDist, 1e-4f);
    const float safeFar   = std::max(farDist, safeNear + 1e-3f);
    const float safeAsp   = std::max(aspect, 1e-3f);
    const float safeTan   = std::max(tanHalfFov, 1e-3f);
    const float cornerTan = std::sqrt(1.0f + safeAsp * safeAsp) * safeTan;
    const float cornerSq  = cornerTan * cornerTan;

    // Minimal bounding sphere centered on the camera view axis: tighter than a
    // frustum-midpoint sphere and strictly independent of camera orientation.
    float centerDist = 0.0f;
    float radius     = 0.0f;
    if (cornerSq * (safeFar + safeNear) >= (safeFar - safeNear)) {
        centerDist = safeFar;
        radius     = safeFar * cornerTan;
    } else {
        centerDist     = 0.5f * (safeFar + safeNear) * (1.0f + cornerSq);
        const float dz = safeFar - centerDist;
        const float rf = safeFar * cornerTan;
        radius         = std::sqrt(dz * dz + rf * rf);
    }

    // Add 3 texels of margin per side (6 / res on the radius, since width = 2r)
    // so floor-snapping (<= 1 texel) and normal bias (<= 1.6 texels) keep all
    // frustum corners inside [0, 1].
    radius *= 1.0f + 6.0f / safeRes;
    radius                = std::ceil(radius * 16.0f) / 16.0f;
    const float invTexels = 2.0f / safeRes;
    radius                = std::ceil(radius / invTexels) * invTexels;

    const Mat4x4 invCamView = Inverse(cam.GetViewMatrix());
    FVec3        center     = TransformPoint(invCamView, FVec3 {0.0f, 0.0f, -centerDist});

    FVec3       centerLight   = TransformPoint(lightView, center);
    const float texelsPerUnit = safeRes / (radius * 2.0f);
    const float texelWorld    = 1.0f / texelsPerUnit;

    centerLight.x = std::floor(centerLight.x * texelsPerUnit) / texelsPerUnit;
    centerLight.y = std::floor(centerLight.y * texelsPerUnit) / texelsPerUnit;

    center = TransformPoint(Inverse(lightView), centerLight);

    float offset  = Shadows::BaseOffset;
    float farClip = Shadows::BaseDepth;

    if (safeFar > 550.0f) {
        offset  = Shadows::FarOffset;
        farClip = Shadows::FarDepth;
    }

    // Keep the full bounding sphere inside [NearClip, farClip] for wide FOVs and
    // distant cascades, while keeping BaseOffset of upwind room for casters.
    offset  = std::max(offset, radius + Shadows::NearClip + Shadows::BaseOffset);
    farClip = std::max(farClip, offset + radius + 4.0f * texelWorld);

    const FVec3  cascadeLightPos  = center + sunDir * offset;
    const Mat4x4 cascadeLightView = CreateLookAt(cascadeLightPos, center, {0.0f, 1.0f, 0.0f});
    const Mat4x4 cascadeLightProj = CreateOrtho(-radius, radius, -radius, radius, Shadows::NearClip, farClip);

    return cascadeLightProj * cascadeLightView;
}

}
