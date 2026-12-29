// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Constants.hpp"
#include "Render/FeatureBank.hpp"
#include "Render/FrameExecution.hpp"
#include "Render/Passes/Lighting/Emissive.hpp"
#include "Render/PipelineFormats.hpp"
#include "Render/SceneBindings.hpp"
#include "Render/SceneHeapLayout.hpp"
#include <ShaderBindings.hpp>
#include <Core/EngineLog.hpp>
#include <Core/Error.hpp>
#include <array>
#include <cstring>
#include <format>
#include <span>

namespace ZHLN::Renderer {

auto FeatureBank::BuildEmissivePipeline() -> std::expected<void, ErrorCode> {
    static_assert(
        Vk::ColorAttachmentWriteMask<Passes::Emissive, Res_LightingGI>() ==
            (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT),
        "Deferred emission must not write LightingGI alpha"
    );
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::BasicVSEmissive, Shaders::Modules::EmissivePS>(),
        "Emissive pipeline shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    const auto*          sceneMappings = mappingArena.Map(bindings.sceneHeapMappings);
    return LoadAndCreateShaders(Vk::MakeStageSource<Shaders::Modules::BasicVSEmissive>(), Vk::MakeStageSource<Shaders::Modules::EmissivePS>())
        .and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return Vk::PipelineBuilder {}
                .Shaders(shaders.View())
                .HeapMappings(sceneMappings, sceneMappings)
                .ColorFormats({VK_FORMAT_R16G16B16A16_SFLOAT})
                .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                .DepthTest(true)
                .DepthWrite(false)
                .DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL)
                .DynamicCullMode()
                .AdditiveRGBPreserveAlpha()
                .ColorWriteMask(Vk::ColorAttachmentWriteMask<Passes::Emissive, Res_LightingGI>())
                .Binaries(&device.pipelineBinaries)
                .Build(device.ctx.Device())
                .transform([&](auto&& pipeline) -> auto { forward.emissive = std::forward<decltype(pipeline)>(pipeline); });
        });
}


auto FeatureBank::BuildForwardCapturePipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<
            kSceneHeapSet0, Shaders::Modules::BasicVSForward, Shaders::Modules::ForwardCapturePS, Shaders::Modules::BasicTask,
            Shaders::Modules::BasicMeshForward>(),
        "Forward capture shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    forward.oitSupported = device.ctx.HasFeature<VkPhysicalDeviceFeatures2>([](const auto& f) {
        return f.features.fragmentStoresAndAtomics == VK_TRUE;
    });
    if (!forward.oitSupported) {
        kLog.Warn("fragmentStoresAndAtomics unavailable; transparent forward pass falls back to direct alpha blending.");
        return {};
    }

    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    const auto*          sceneMappings = mappingArena.Map(bindings.sceneHeapMappings);

    auto vsResult = LoadAndCreateShaders(
        Vk::MakeStageSource<Shaders::Modules::BasicVSForward>(), Vk::MakeStageSource<Shaders::Modules::ForwardCapturePS>()
    );
    if (!vsResult) {
        return std::unexpected(vsResult.error());
    }

    auto capRes = Vk::PipelineBuilder<0, true> {}
                      .Shaders(vsResult->View())
                      .HeapMappings(sceneMappings, sceneMappings)
                      .DepthOnly()
                      .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                      .DepthTest(true)
                      .DepthWrite(false)
                      .DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL)
                      .DynamicCullMode()
                      .ColorWriteEnable(false)
                      .Binaries(&device.pipelineBinaries)
                      .Build(device.ctx.Device());
    if (!capRes) {
        return std::unexpected(capRes.error());
    }
    forward.transCapture = std::move(*capRes);

    if (device.ctx.MeshShadersSupported()) {
        auto meshShaders = Vk::ShaderStagesView::CreateMesh<
            Shaders::Modules::BasicTask, Shaders::Modules::BasicMeshForward, Shaders::Modules::ForwardCapturePS>();
        if (meshShaders) {
            auto meshRes = Vk::PipelineBuilder<0, true> {}
                               .Shaders(*meshShaders)
                               .HeapMappings(sceneMappings, sceneMappings)
                               .DepthOnly()
                               .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                               .DepthTest(true)
                               .DepthWrite(false)
                               .DepthCompare(VK_COMPARE_OP_LESS_OR_EQUAL)
                               .DynamicCullMode()
                               .ColorWriteEnable(false)
                               .Binaries(&device.pipelineBinaries)
                               .Build(device.ctx.Device());
            if (meshRes) {
                forward.transCaptureMesh = std::move(*meshRes);
            } else {
                kLog.Warn("Forward capture mesh pipeline failed to build; using vertex capture path.");
            }
        }
    }

    return {};
}


auto FeatureBank::BuildParticlePipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::ParticleUpdateCS, Shaders::Modules::ParticleRenderVS, Shaders::Modules::ParticleRenderPS>(),
        "Particle shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    auto csShader = Vk::CreateShaderDesc<Shaders::Modules::ParticleUpdateCS>();

    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    const auto*          sceneMappings = mappingArena.Map(bindings.sceneHeapMappings);

    if (auto built = particleUpdate.particles.BuildHeap(device.ctx.Device(), csShader, sceneMappings, 0, &device.pipelineBinaries); !built) {
        return std::unexpected(built.error());
    }

    return LoadAndCreateShaders(Vk::MakeStageSource<Shaders::Modules::ParticleRenderVS>(), Vk::MakeStageSource<Shaders::Modules::ParticleRenderPS>())
        .and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return Vk::PipelineBuilder {}
                .Shaders(shaders.View())
                .HeapMappings(sceneMappings, sceneMappings)
                .ColorFormats({VK_FORMAT_R16G16B16A16_SFLOAT})
                .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                .DepthTest(true)
                .DepthWrite(false)
                .AdditiveBlend()
                .AlphaBlend()
                .CullNone()
                .Binaries(&device.pipelineBinaries)
                .Build(device.ctx.Device())
                .transform([&](auto&& pipeline) -> auto { forward.particles = std::forward<decltype(pipeline)>(pipeline); });
        });
}


auto FeatureBank::BuildMeshParticlePipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<
            kSceneHeapSet0, Shaders::Modules::MeshParticleUpdateCS, Shaders::Modules::MeshParticleRenderVS, Shaders::Modules::MeshParticleRenderPS,
            Shaders::Modules::MeshParticleShadowVS, Shaders::Modules::MeshParticleShadowPS>(),
        "Mesh particle shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    auto csMeshShader = Vk::CreateShaderDesc<Shaders::Modules::MeshParticleUpdateCS>();

    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    const auto*          sceneMappings = mappingArena.Map(bindings.sceneHeapMappings);

    if (!particleUpdate.mesh.BuildHeap(device.ctx.Device(), csMeshShader, sceneMappings, 0, &device.pipelineBinaries)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    return LoadAndCreateShaders(Vk::MakeStageSource<Shaders::Modules::MeshParticleRenderVS>(), Vk::MakeStageSource<Shaders::Modules::MeshParticleRenderPS>())
        .and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return Vk::PipelineBuilder<ActiveGBuffer::count, true> {}
                .Shaders(shaders.View())
                .HeapMappings(sceneMappings, sceneMappings)
                .ColorFormats(ActiveGBuffer::array)
                .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                .DepthTest(true)
                .DepthWrite(true)
                .CullBack()
                .Binaries(&device.pipelineBinaries)
                .Build(device.ctx.Device())
                .transform([&](auto&& pipeline) -> auto { meshParticles.render = std::forward<decltype(pipeline)>(pipeline); });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            return LoadAndCreateShaders(
                       Vk::MakeStageSource<Shaders::Modules::MeshParticleShadowVS>(), Vk::MakeStageSource<Shaders::Modules::MeshParticleShadowPS>()
            )
                .and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
                    return Vk::PipelineBuilder<0, true> {}
                        .Shaders(shaders.View())
                        .HeapMappings(sceneMappings, sceneMappings)
                        .DepthOnly()
                        .DepthFormat(VK_FORMAT_D32_SFLOAT)
                        .ViewMask(Shadow::kCascadeViewMask)
                        .CullNone()
                        .Binaries(&device.pipelineBinaries)
                        .Build(device.ctx.Device())
                        .transform([&](auto&& pipeline) -> auto { meshParticles.shadow = std::forward<decltype(pipeline)>(pipeline); });
                });
        });
}


auto FeatureBank::BuildSkinningPipeline() -> std::expected<void, ErrorCode> {
    const auto source = Vk::MakeStageSource<Shaders::Modules::SkinningCS>();
    const auto loaded = LoadShaderData(source);
    const auto bytes  = loaded.Code();
    if (bytes.empty()) {
        return std::unexpected(Vk::ShaderStageCreationError::ShaderLoadingFailed);
    }

    const Vk::ShaderDesc shader = Vk::CreateShaderDesc(bytes, source.entryPoint);
    return compute.skinning.BuildHeap(device.ctx.Device(), shader, nullptr, 0, &device.pipelineBinaries);
}


auto FrameExecution::InitLineBuffers() noexcept -> std::expected<void, ErrorCode> {
    PerFrame<Vk::TypedBuffer<LineVertex>> created;
    defer _([&] {
        for (auto& buffer: created) {
            device.allocator.DestroyBuffer(buffer);
        }
    });

    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
        // Host-visible and mapped: the CPU appends lines to it every frame, so there
        // is nothing to stage. Shared across queues for the same reason emitter
        // storage is.
        auto res = Vk::TypedBuffer<LineVertex>::Create(
            device.allocator, kMaxLineVertices, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU,
            Vk::QueueSharing::AnyQueue
        );
        if (!res) [[unlikely]] {
            return std::unexpected(res.error());
        }
        created[i] = std::move(*res);
    }

    for (auto& buffer: frames.lineVbos) {
        device.allocator.DestroyBuffer(buffer);
    }
    frames.lineVbos = std::move(created);
    return {};
}


auto FrameExecution::InitDebugVertexBuffers() noexcept -> std::expected<void, ErrorCode> {
    // One buffer per frame holds the positions and then the surfaces, in the two
    // halves of one allocation, so this one stays byte-addressed: it is two streams
    // of two different types, and the draw reads each half by its own address.
    const size_t bufferSize = kMaxDebugVertices * (sizeof(VertexPosition) + sizeof(VertexSurface));

    PerFrame<Vk::Buffer> created;
    defer _([&] {
        for (auto& buffer: created) {
            device.allocator.DestroyBuffer(buffer);
        }
    });

    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
        auto res = Vk::Buffer::Create(
            device.allocator, bufferSize, Vk::BufferUsage::Vertex | Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress,
            Vk::MemoryUsage::CPUToGPU
        );
        if (!res) [[unlikely]] {
            return std::unexpected(res.error());
        }
        created[i] = std::move(*res);
    }

    for (auto& buffer: frames.debugVertexBuffers) {
        device.allocator.DestroyBuffer(buffer);
    }
    frames.debugVertexBuffers = std::move(created);
    return {};
}


auto FeatureBank::BuildLinePipeline() -> std::expected<void, ErrorCode> {
    return LoadAndCreateShaders(Vk::MakeStageSource<Shaders::Modules::DebugLineVS>(), Vk::MakeStageSource<Shaders::Modules::DebugLinePS>())
        .and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return Vk::PipelineBuilder<1, true> {}
                .Shaders(shaders.View())
                .ColorFormats({VK_FORMAT_R16G16B16A16_SFLOAT})
                .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                .DepthTest(true)
                .DepthWrite(false)
                .Topology(VK_PRIMITIVE_TOPOLOGY_LINE_LIST)
                .CullNone()
                .AlphaBlend()
                .Binaries(&device.pipelineBinaries)
                .Build(device.ctx.Device())
                .transform([&](auto&& pipeline) -> auto { forward.line = std::forward<decltype(pipeline)>(pipeline); });
        });
}


auto FeatureBank::InitShadowResources() -> std::expected<void, ErrorCode> {
    bindings.shadowSampler = Vk::Sampler::Shadow();

    return frame.targets
        .InitShadows()

        .and_then([&]() -> std::expected<void, ErrorCode> { return shadows.InitResources(device.allocator); })

        .and_then([&]() -> auto {
            return CreatePerFrame<FrameUniforms>(
                device.allocator, 1, Vk::BufferUsage::Uniform | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
            )
                .transform_error([](auto err) -> ErrorCode { return err; });
        })

        .and_then([&](auto&& fub) -> auto {
            frame.frames.frameUniformBuffers = std::forward<decltype(fub)>(fub);
            return CreatePerFrame<Light>(
                device.allocator, kMaxSceneLights, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
            )
                .transform_error([](auto err) -> ErrorCode { return err; });
        })

        .and_then([&](auto&& lsb) -> auto {
            frame.frames.lightStorageBuffers = std::forward<decltype(lsb)>(lsb);
            return CreatePerFrame<ShadowTile>(
                device.allocator, ShadowAtlas::kMaxTiles, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
            )
                .transform_error([](auto err) -> ErrorCode { return err; });
        })

        .transform([&](auto&& stb) -> void { frame.frames.shadowTileBuffers = std::forward<decltype(stb)>(stb); });
}


auto FeatureBank::BuildDecalPipeline() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet1, Shaders::Modules::DecalVS, Shaders::Modules::DecalPS>(),
        "Decal shaders must bind GlobalSceneRegistry at Set 1 (matching sceneSet1HeapMappings) and pass-local bindings at Set 0."
    );
    static constexpr std::array<VkFormat, 2> decalFormats = {Res_SceneColor::format, Res_NormRough::format};

    const std::array reflectInputs = {
        Vk::ReflectedStageInput {.shader = Vk::CreateShaderDesc<Shaders::Modules::DecalVS>(), .stage = VK_SHADER_STAGE_VERTEX_BIT},
        Vk::ReflectedStageInput {.shader = Vk::CreateShaderDesc<Shaders::Modules::DecalPS>(), .stage = VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    if (!decals.layout.Build(device.ctx.Device(), std::span {reflectInputs})) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    bindings.BuildDecalHeapMappings(resources.textureManager);

    // Set 0 (the decal's own depth + point sampler) followed by the shared Set-1
    // scene block, materialized into one pMappings list.
    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    const auto*          decalMappings = mappingArena.Map(bindings.decalHeapMappings, bindings.sceneSet1HeapMappings);

    return LoadAndCreateShaders(Vk::MakeStageSource<Shaders::Modules::DecalVS>(), Vk::MakeStageSource<Shaders::Modules::DecalPS>())
        .and_then([&](auto&& shaders) -> std::expected<void, ErrorCode> {
            return Vk::PipelineBuilder<2, true> {}
                .Shaders(shaders.View())
                .HeapMappings(decalMappings, decalMappings)
                .ColorFormats(decalFormats)
                .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                .DepthTest(true)
                .DepthWrite(false)
                .CullFront()
                .AlphaBlend()
                .Binaries(&device.pipelineBinaries)
                .Build(device.ctx.Device())
                .transform([&](auto&& pipeline) -> auto { decals.pass = std::forward<decltype(pipeline)>(pipeline); });
        });
}


auto FeatureBank::InitCSGPipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::BasicVS, Shaders::Modules::BasicPS>(),
        "CSG pipeline shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    auto shaders = LoadAndCreateShaders(Vk::MakeStageSource<Shaders::Modules::BasicVS>(), Vk::MakeStageSource<Shaders::Modules::BasicPS>());
    if (!shaders) {
        return std::unexpected(shaders.error());
    }

    const auto stages = shaders->View();

    // Three stencil variants, one mapping table: materialize once.
    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    const auto*          sceneMappings = mappingArena.Map(bindings.sceneHeapMappings);

    return Vk::PipelineBuilder<ActiveGBuffer::count, true> {}
        .Shaders(stages)
        .HeapMappings(sceneMappings, sceneMappings)
        .ColorFormats(ActiveGBuffer::array)
        .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
        .DepthTest(true)
        .DepthWrite(false)
        .CullNone()
        .ColorWriteEnable(false)
        .StencilWriteMask(1)
        .Binaries(&device.pipelineBinaries)
        .Build(device.ctx.Device())
        .and_then([&](auto&& writePipeline) -> auto {
            csg.write = std::forward<decltype(writePipeline)>(writePipeline);

            return Vk::PipelineBuilder<ActiveGBuffer::count, true> {}
                .Shaders(stages)
                .HeapMappings(sceneMappings, sceneMappings)
                .ColorFormats(ActiveGBuffer::array)
                .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                .DepthTest(true)
                .DepthWrite(true)
                .CullBack()
                .StencilCompareMask(VK_COMPARE_OP_NOT_EQUAL, 1)
                .Binaries(&device.pipelineBinaries)
                .Build(device.ctx.Device())
                .transform_error([](auto e) -> ErrorCode { return e; });
        })
        .and_then([&](auto&& diffPipeline) -> auto {
            csg.difference = std::forward<decltype(diffPipeline)>(diffPipeline);

            return Vk::PipelineBuilder<ActiveGBuffer::count, true> {}
                .Shaders(stages)
                .HeapMappings(sceneMappings, sceneMappings)
                .ColorFormats(ActiveGBuffer::array)
                .DepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT)
                .DepthTest(true)
                .DepthWrite(true)
                .CullBack()
                .StencilCompareMask(VK_COMPARE_OP_EQUAL, 1)
                .Binaries(&device.pipelineBinaries)
                .Build(device.ctx.Device())
                .transform_error([](auto e) -> ErrorCode { return e; });
        })
        .transform([&](auto&& intersectPipeline) -> auto { csg.intersection = std::forward<decltype(intersectPipeline)>(intersectPipeline); });
}


auto FeatureBank::BuildHangGpuPipeline() -> std::expected<void, ErrorCode> {
    auto built = [&]() -> std::expected<void, ErrorCode> {
        const auto source = Vk::MakeStageSource<Shaders::Modules::HangGpuCS>();
        const auto loaded = LoadShaderData(source);
        const auto bytes  = loaded.Code();
        if (bytes.empty()) {
            return std::unexpected(Vk::ShaderStageCreationError::ShaderLoadingFailed);
        }

        const Vk::ShaderDesc shader = Vk::CreateShaderDesc(bytes, source.entryPoint);
        return compute.hangGpu.BuildHeap(device.ctx.Device(), shader, nullptr, 0, &device.pipelineBinaries);
    }();
    if (!built) {
        kLog.Warn("hang_gpu pipeline unavailable ({}); ProvokeDeviceLost is a no-op.", built.error());
    }
    return {};
}


auto FeatureBank::BuildHiZPipeline() -> std::expected<void, ErrorCode> {
    auto shader = Vk::CreateShaderDesc<Shaders::Modules::HizGenerateCS>();
    if (!culling.hizDescLayout.Build(device.ctx.Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    if (auto built = Vk::BuildHeapPassBindings(
            bindings.heapManager, culling.hizDescLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, culling.hizHeapBindings
        );
        !built) {
        return std::unexpected(built.error());
    }

    Vk::HeapMappingArena mappingArena {bindings.heapManager};
    return culling.hizGeneratePass.BuildHeap(
        device.ctx.Device(), shader, mappingArena.Map(culling.hizHeapBindings.mappings), culling.hizHeapBindings.indexPushOffset, &device.pipelineBinaries
    );
}


auto FeatureBank::InitCullingResources() -> std::expected<void, ErrorCode> {
    auto cullingShader = Vk::CreateShaderDesc<Shaders::Modules::CullingCS>();
    if (!culling.cullingLayout.Build(device.ctx.Device(), cullingShader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    auto clusterCullingShader = Vk::CreateShaderDesc<Shaders::Modules::ClusterCullingCS>();
    auto clusterDispatch      = Vk::ReflectComputeDispatchSize(clusterCullingShader);
    if (!clusterDispatch) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    const size_t numClusters = static_cast<size_t>((*clusterDispatch)[0]) * (*clusterDispatch)[1] * (*clusterDispatch)[2];

    if (auto built = Vk::BuildHeapPassBindings(
            bindings.heapManager, culling.cullingLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, culling.cullingHeapBindings
        );
        !built) {
        return std::unexpected(built.error());
    }

    constexpr Vk::BufferUsage kInstanceUsage  = Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress;
    constexpr Vk::BufferUsage kIndirectUsage  = Vk::BufferUsage::Storage | Vk::BufferUsage::Indirect | Vk::BufferUsage::TransferDst |
                                                Vk::BufferUsage::TransferSrc | Vk::BufferUsage::ShaderDeviceAddress;
    constexpr Vk::BufferUsage kCandidateUsage = Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress;
    constexpr Vk::BufferUsage kCountUsage     = Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::TransferSrc |
                                                Vk::BufferUsage::ShaderDeviceAddress;

    return std::expected<void, ErrorCode> {}
        .and_then([&]() -> std::expected<void, ErrorCode> {
            return CreatePerFrame<InstanceData>(device.allocator, kGpuCullingMaxInstances, kInstanceUsage, Vk::MemoryUsage::CPUToGPU)
                .and_then([&](auto&& idb) {
                    frame.frames.instanceDataBuffers = std::forward<decltype(idb)>(idb);
                    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
                        Vk::Debug::SetBufferName(device.ctx, frame.frames.instanceDataBuffers[i].Handle(), std::format("InstanceData.Frame{}", i));
                    }
                    return CreatePerFrame<VkDrawIndirectCommand>(device.allocator, kGpuCullingMaxInstances, kIndirectUsage, Vk::MemoryUsage::GPUOnly);
                })
                .and_then([&](auto&& icb1) {
                    frame.frames.indirectCommandsBuffers = std::forward<decltype(icb1)>(icb1);
                    return CreatePerFrame<VkDrawIndirectCommand>(device.allocator, kGpuCullingMaxInstances, kIndirectUsage, Vk::MemoryUsage::GPUOnly);
                })
                .and_then([&](auto&& icb2) {
                    frame.frames.indirectCommandsBuffersPass2 = std::forward<decltype(icb2)>(icb2);
                    return CreatePerFrame<uint32_t>(device.allocator, kGpuCullingMaxInstances, kCandidateUsage, Vk::MemoryUsage::GPUOnly);
                })
                .and_then([&](auto&& spcb) {
                    frame.frames.secondPassCandidatesBuffers = std::forward<decltype(spcb)>(spcb);
                    return CreatePerFrame<uint32_t>(device.allocator, 1, kCountUsage, Vk::MemoryUsage::GPUOnly);
                })
                .transform([&](auto&& spcnt) { frame.frames.secondPassCountBuffers = std::forward<decltype(spcnt)>(spcnt); });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            Vk::HeapMappingArena mappingArena {bindings.heapManager};
            return culling.cullingPass.BuildHeap(
                device.ctx.Device(), cullingShader, mappingArena.Map(culling.cullingHeapBindings.mappings), culling.cullingHeapBindings.indexPushOffset,
                &device.pipelineBinaries
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            // Bounds, grid and counter are written by compute and read by graphics,
            // so they are shared across every family the device exposes. Which
            // families those are is the allocator's business now: it deduplicated
            // them when it was bound to the device.
            auto bounds = Vk::TypedBuffer<ClusterBounds>::Create(
                device.allocator, numClusters, Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress,
                Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue
            );
            if (!bounds) {
                return std::unexpected(bounds.error());
            }
            clusterBoundsBuffer = std::move(*bounds);

            if (!culling.clusterCullingDescLayout.Build(device.ctx.Device(), clusterCullingShader, VK_SHADER_STAGE_COMPUTE_BIT)) {
                return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
            }
            if (auto built = Vk::BuildHeapPassBindings(
                    bindings.heapManager, culling.clusterCullingDescLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame,
                    culling.clusterCullingHeapBindings
                );
                !built) {
                return std::unexpected(built.error());
            }

            constexpr Vk::BufferUsage kClusterGridUsage   = Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress;
            constexpr Vk::BufferUsage kLightIndexUsage    = Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress;
            constexpr Vk::BufferUsage kGlobalCounterUsage = Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress;

            return CreatePerFrame<ClusterVolume>(device.allocator, numClusters, kClusterGridUsage, Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue)
                .and_then([&](auto&& cgb) {
                    frame.frames.clusterGridBuffers = std::forward<decltype(cgb)>(cgb);
                    return CreatePerFrame<uint32_t>(device.allocator, numClusters * 64, kLightIndexUsage, Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue);
                })
                .and_then([&](auto&& lsb) {
                    frame.frames.lightIndexListBuffers = std::forward<decltype(lsb)>(lsb);
                    return CreatePerFrame<uint32_t>(device.allocator, 1, kGlobalCounterUsage, Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue);
                })
                .and_then([&](auto&& gcb) -> std::expected<void, ErrorCode> {
                    frame.frames.globalCounterBuffers = std::forward<decltype(gcb)>(gcb);
                    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
                        if (auto immediate = Vk::ExecuteImmediate(
                                device.graphicsCmdRing,
                                [&](VkCommandBuffer cmd) -> void {
                                    Vk::FillBuffer(cmd, frame.frames.clusterGridBuffers[i], 0, 0u);
                                    Vk::FillBuffer(cmd, frame.frames.globalCounterBuffers[i], 0, 0u);
                                    Vk::BufferBarrier::Record(
                                        cmd,
                                        std::to_array({
                                            frame.frames.clusterGridBuffers[i].BarrierForComputeReadWrite(),
                                            frame.frames.globalCounterBuffers[i].BarrierForComputeReadWrite(),
                                        })
                                    );
                                }
                            );
                            !immediate) [[unlikely]] {
                            return std::unexpected(immediate.error());
                        }
                    }
                    return {};
                });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            auto bDesc = Vk::CreateShaderDesc<Shaders::Modules::ClusterBoundsCS>();
            if (!culling.clusterBoundsDescLayout.Build(device.ctx.Device(), bDesc, VK_SHADER_STAGE_COMPUTE_BIT)) {
                return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
            }
            if (auto built = Vk::BuildHeapPassBindings(
                    bindings.heapManager, culling.clusterBoundsDescLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame,
                    culling.clusterBoundsHeapBindings
                );
                !built) {
                return std::unexpected(built.error());
            }
            Vk::HeapMappingArena mappingArena {bindings.heapManager};
            return culling.clusterBoundsPass.BuildHeap(
                device.ctx.Device(), bDesc, mappingArena.Map(culling.clusterBoundsHeapBindings.mappings), culling.clusterBoundsHeapBindings.indexPushOffset,
                &device.pipelineBinaries
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            Vk::HeapMappingArena mappingArena {bindings.heapManager};
            return culling.clusterCullingPass.BuildHeap(
                device.ctx.Device(), clusterCullingShader, mappingArena.Map(culling.clusterCullingHeapBindings.mappings),
                culling.clusterCullingHeapBindings.indexPushOffset, &device.pipelineBinaries
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            if (!device.ctx.RayTracingSupported()) {
                return {};
            }
            const Vk::AccelerationStructureSizes tlasSizes = Vk::GetTLASSizes(device.ctx.Device(), kGpuCullingMaxInstances);

            return CreatePerFrame(
                       device.allocator, tlasSizes.acceleration_structure_size, Vk::BufferUsage::AccelerationStructureStorage | Vk::BufferUsage::ShaderDeviceAddress,
                       Vk::MemoryUsage::GPUOnly
            )
                .and_then([&](auto&& tb) {
                    frame.frames.tlasBuffer = std::forward<decltype(tb)>(tb);
                    return CreatePerFrame(
                        device.allocator, tlasSizes.build_scratch_size, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::GPUOnly,
                        device.ctx.AccelerationStructureScratchAlignment()
                    );
                })
                .and_then([&](auto&& tsb) {
                    frame.frames.tlasScratchBuffer = std::forward<decltype(tsb)>(tsb);
                    return CreatePerFrame<VkAccelerationStructureInstanceKHR>(
                        device.allocator, kGpuCullingMaxInstances, Vk::BufferUsage::ShaderDeviceAddress | Vk::BufferUsage::AccelerationStructureBuildInput,
                        Vk::MemoryUsage::CPUToGPU
                    );
                })
                .and_then([&](auto&& tib) -> std::expected<void, ErrorCode> {
                    frame.frames.tlasInstanceBuffers = std::forward<decltype(tib)>(tib);
                    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
                        auto tlas = Vk::CreateAccelerationStructure(
                            device.ctx.Device(), frame.frames.tlasBuffer[i].Handle(), tlasSizes.acceleration_structure_size, Vk::AccelerationStructureType::TopLevel
                        );
                        if (!tlas) {
                            return std::unexpected(tlas.error());
                        }
                        frame.frames.tlas[i] = std::move(*tlas);
                        if (!frame.frames.tlas[i].Valid()) {
                            return std::unexpected(Vk::RaytracingError::AccelerationStructureCreationFailed);
                        }
                        frame.frames.tlasAddresses[i] = Vk::DeviceAddress<> {Vk::GetAccelerationStructureAddress(device.ctx.Device(), frame.frames.tlas[i].Get())};
                    }
                    return {};
                });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildSkinningPipeline(); });
}

} // namespace ZHLN::Renderer
