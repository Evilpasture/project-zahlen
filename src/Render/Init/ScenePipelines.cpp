// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include "Render/Internal.hpp"
#include "Render/Passes/Lighting/Emissive.hpp"
#include "Render/PipelineFormats.hpp"
#include "Render/SceneHeapLayout.hpp"
#include <ShaderBindings.hpp>
#include <Core/Error.hpp>
#include <Core/EngineLog.hpp>
#include <array>
#include <cstring>
#include <format>
#include <span>

namespace ZHLN::Renderer {

auto Context::Impl::BuildEmissivePipeline() -> std::expected<void, ErrorCode> {
    static_assert(
        Vk::ColorAttachmentWriteMask<Passes::Emissive, Res_LightingGI>() ==
            (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT),
        "Deferred emission must not write LightingGI alpha"
    );
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::BasicVSEmissive, Shaders::Modules::EmissivePS>(),
        "Emissive pipeline shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    Vk::HeapMappingArena mappingArena {heapManager};
    const auto*          sceneMappings = mappingArena.Map(sceneHeapMappings);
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
                .Binaries(&pipelineBinaries)
                .Build(ctx.Device())
                .transform([&](auto&& pipeline) -> auto { forward.emissive = std::forward<decltype(pipeline)>(pipeline); });
        });
}

auto Context::Impl::BuildForwardCapturePipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<
            kSceneHeapSet0, Shaders::Modules::BasicVSForward, Shaders::Modules::ForwardCapturePS, Shaders::Modules::BasicTask,
            Shaders::Modules::BasicMeshForward>(),
        "Forward capture shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    forward.oitSupported = ctx.HasFeature<VkPhysicalDeviceFeatures2>([](const auto& f) {
        return f.features.fragmentStoresAndAtomics == VK_TRUE;
    });
    if (!forward.oitSupported) {
        kLog.Warn("fragmentStoresAndAtomics unavailable; transparent forward pass falls back to direct alpha blending.");
        return {};
    }

    Vk::HeapMappingArena mappingArena {heapManager};
    const auto*          sceneMappings = mappingArena.Map(sceneHeapMappings);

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
                      .Binaries(&pipelineBinaries)
                      .Build(ctx.Device());
    if (!capRes) {
        return std::unexpected(capRes.error());
    }
    forward.transCapture = std::move(*capRes);

    if (ctx.MeshShadersSupported()) {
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
                               .Binaries(&pipelineBinaries)
                               .Build(ctx.Device());
            if (meshRes) {
                forward.transCaptureMesh = std::move(*meshRes);
            } else {
                kLog.Warn("Forward capture mesh pipeline failed to build; using vertex capture path.");
            }
        }
    }

    return {};
}

auto Context::Impl::BuildParticlePipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet0, Shaders::Modules::ParticleUpdateCS, Shaders::Modules::ParticleRenderVS, Shaders::Modules::ParticleRenderPS>(),
        "Particle shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    auto csShader = Vk::CreateShaderDesc<Shaders::Modules::ParticleUpdateCS>();

    Vk::HeapMappingArena mappingArena {heapManager};
    const auto*          sceneMappings = mappingArena.Map(sceneHeapMappings);

    if (auto built = particleUpdate.particles.BuildHeap(ctx.Device(), csShader, sceneMappings, 0, &pipelineBinaries); !built) {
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
                .Binaries(&pipelineBinaries)
                .Build(ctx.Device())
                .transform([&](auto&& pipeline) -> auto { forward.particles = std::forward<decltype(pipeline)>(pipeline); });
        });
}

auto Context::Impl::BuildMeshParticlePipelines() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<
            kSceneHeapSet0, Shaders::Modules::MeshParticleUpdateCS, Shaders::Modules::MeshParticleRenderVS, Shaders::Modules::MeshParticleRenderPS,
            Shaders::Modules::MeshParticleShadowVS, Shaders::Modules::MeshParticleShadowPS>(),
        "Mesh particle shaders must bind GlobalSceneRegistry at Set 0 (matching sceneHeapMappings)."
    );
    auto csMeshShader = Vk::CreateShaderDesc<Shaders::Modules::MeshParticleUpdateCS>();

    Vk::HeapMappingArena mappingArena {heapManager};
    const auto*          sceneMappings = mappingArena.Map(sceneHeapMappings);

    if (!particleUpdate.mesh.BuildHeap(ctx.Device(), csMeshShader, sceneMappings, 0, &pipelineBinaries)) {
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
                .Binaries(&pipelineBinaries)
                .Build(ctx.Device())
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
                        .Binaries(&pipelineBinaries)
                        .Build(ctx.Device())
                        .transform([&](auto&& pipeline) -> auto { meshParticles.shadow = std::forward<decltype(pipeline)>(pipeline); });
                });
        });
}

auto Context::Impl::BuildSkinningPipeline() -> std::expected<void, ErrorCode> {
    const auto source = Vk::MakeStageSource<Shaders::Modules::SkinningCS>();
    const auto loaded = LoadShaderData(source);
    const auto bytes  = loaded.Code();
    if (bytes.empty()) {
        return std::unexpected(Vk::ShaderStageCreationError::ShaderLoadingFailed);
    }

    const Vk::ShaderDesc shader = Vk::CreateShaderDesc(bytes, source.entryPoint);
    return compute.skinning.BuildHeap(ctx.Device(), shader, nullptr, 0, &pipelineBinaries);
}

auto Context::Impl::InitLineBuffers() noexcept -> std::expected<void, ErrorCode> {
    PerFrame<Vk::TypedBuffer<LineVertex>> created;
    defer _([&] {
        for (auto& buffer: created) {
            allocator.DestroyBuffer(buffer);
        }
    });

    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
        // Host-visible and mapped: the CPU appends lines to it every frame, so there
        // is nothing to stage. Shared across queues for the same reason emitter
        // storage is.
        auto res = Vk::TypedBuffer<LineVertex>::Create(
            allocator, kMaxLineVertices, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU,
            Vk::QueueSharing::AnyQueue
        );
        if (!res) [[unlikely]] {
            return std::unexpected(res.error());
        }
        created[i] = std::move(*res);
    }

    for (auto& buffer: frames.lineVbos) {
        allocator.DestroyBuffer(buffer);
    }
    frames.lineVbos = std::move(created);
    return {};
}

auto Context::Impl::InitDebugVertexBuffers() noexcept -> std::expected<void, ErrorCode> {
    // One buffer per frame holds the positions and then the surfaces, in the two
    // halves of one allocation, so this one stays byte-addressed: it is two streams
    // of two different types, and the draw reads each half by its own address.
    const size_t bufferSize = kMaxDebugVertices * (sizeof(VertexPosition) + sizeof(VertexSurface));

    PerFrame<Vk::Buffer> created;
    defer _([&] {
        for (auto& buffer: created) {
            allocator.DestroyBuffer(buffer);
        }
    });

    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
        auto res = Vk::Buffer::Create(
            allocator, bufferSize, Vk::BufferUsage::Vertex | Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress,
            Vk::MemoryUsage::CPUToGPU
        );
        if (!res) [[unlikely]] {
            return std::unexpected(res.error());
        }
        created[i] = std::move(*res);
    }

    for (auto& buffer: frames.debugVertexBuffers) {
        allocator.DestroyBuffer(buffer);
    }
    frames.debugVertexBuffers = std::move(created);
    return {};
}

auto Context::Impl::BuildLinePipeline() -> std::expected<void, ErrorCode> {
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
                .Binaries(&pipelineBinaries)
                .Build(ctx.Device())
                .transform([&](auto&& pipeline) -> auto { forward.line = std::forward<decltype(pipeline)>(pipeline); });
        });
}

auto Context::Impl::InitShadowResources() -> std::expected<void, ErrorCode> {
    shadowSampler = Vk::Sampler::Shadow();

    return targets
        .InitShadows()

        .and_then([&]() -> std::expected<void, ErrorCode> { return shadows.InitResources(*this); })

        .and_then([&]() -> auto {
            return CreatePerFrame<FrameUniforms>(
                allocator, 1, Vk::BufferUsage::Uniform | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
            )
                .transform_error([](auto err) -> ErrorCode { return err; });
        })

        .and_then([&](auto&& fub) -> auto {
            frames.frameUniformBuffers = std::forward<decltype(fub)>(fub);
            return CreatePerFrame<Light>(
                allocator, kMaxSceneLights, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
            )
                .transform_error([](auto err) -> ErrorCode { return err; });
        })

        .and_then([&](auto&& lsb) -> auto {
            frames.lightStorageBuffers = std::forward<decltype(lsb)>(lsb);
            return CreatePerFrame<ShadowTile>(
                allocator, ShadowAtlas::kMaxTiles, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::CPUToGPU
            )
                .transform_error([](auto err) -> ErrorCode { return err; });
        })

        .transform([&](auto&& stb) -> void { frames.shadowTileBuffers = std::forward<decltype(stb)>(stb); });
}

auto Context::Impl::BuildDecalPipeline() -> std::expected<void, ErrorCode> {
    static_assert(
        SceneBindingsMatchSet<kSceneHeapSet1, Shaders::Modules::DecalVS, Shaders::Modules::DecalPS>(),
        "Decal shaders must bind GlobalSceneRegistry at Set 1 (matching sceneSet1HeapMappings) and pass-local bindings at Set 0."
    );
    static constexpr std::array<VkFormat, 2> decalFormats = {Res_SceneColor::format, Res_NormRough::format};

    const std::array reflectInputs = {
        Vk::ReflectedStageInput {.shader = Vk::CreateShaderDesc<Shaders::Modules::DecalVS>(), .stage = VK_SHADER_STAGE_VERTEX_BIT},
        Vk::ReflectedStageInput {.shader = Vk::CreateShaderDesc<Shaders::Modules::DecalPS>(), .stage = VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    if (!decals.layout.Build(ctx.Device(), std::span {reflectInputs})) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    BuildDecalHeapMappings();

    // Set 0 (the decal's own depth + point sampler) followed by the shared Set-1
    // scene block, materialized into one pMappings list.
    Vk::HeapMappingArena mappingArena {heapManager};
    const auto*          decalMappings = mappingArena.Map(decalHeapMappings, sceneSet1HeapMappings);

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
                .Binaries(&pipelineBinaries)
                .Build(ctx.Device())
                .transform([&](auto&& pipeline) -> auto { decals.pass = std::forward<decltype(pipeline)>(pipeline); });
        });
}

auto Context::Impl::InitCSGPipelines() -> std::expected<void, ErrorCode> {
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
    Vk::HeapMappingArena mappingArena {heapManager};
    const auto*          sceneMappings = mappingArena.Map(sceneHeapMappings);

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
        .Binaries(&pipelineBinaries)
        .Build(ctx.Device())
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
                .Binaries(&pipelineBinaries)
                .Build(ctx.Device())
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
                .Binaries(&pipelineBinaries)
                .Build(ctx.Device())
                .transform_error([](auto e) -> ErrorCode { return e; });
        })
        .transform([&](auto&& intersectPipeline) -> auto { csg.intersection = std::forward<decltype(intersectPipeline)>(intersectPipeline); });
}

auto Context::Impl::BuildHangGpuPipeline() -> std::expected<void, ErrorCode> {
    auto built = [&]() -> std::expected<void, ErrorCode> {
        const auto source = Vk::MakeStageSource<Shaders::Modules::HangGpuCS>();
        const auto loaded = LoadShaderData(source);
        const auto bytes  = loaded.Code();
        if (bytes.empty()) {
            return std::unexpected(Vk::ShaderStageCreationError::ShaderLoadingFailed);
        }

        const Vk::ShaderDesc shader = Vk::CreateShaderDesc(bytes, source.entryPoint);
        return compute.hangGpu.BuildHeap(ctx.Device(), shader, nullptr, 0, &pipelineBinaries);
    }();
    if (!built) {
        kLog.Warn("hang_gpu pipeline unavailable ({}); ProvokeDeviceLost is a no-op.", built.error());
    }
    return {};
}

auto Context::Impl::BuildHiZPipeline() -> std::expected<void, ErrorCode> {
    auto shader = Vk::CreateShaderDesc<Shaders::Modules::HizGenerateCS>();
    if (!culling.hizDescLayout.Build(ctx.Device(), shader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    if (auto built = Vk::BuildHeapPassBindings(
            heapManager, culling.hizDescLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, culling.hizHeapBindings
        );
        !built) {
        return std::unexpected(built.error());
    }

    Vk::HeapMappingArena mappingArena {heapManager};
    return culling.hizGeneratePass.BuildHeap(
        ctx.Device(), shader, mappingArena.Map(culling.hizHeapBindings.mappings), culling.hizHeapBindings.indexPushOffset, &pipelineBinaries
    );
}

auto Context::Impl::InitCullingResources() -> std::expected<void, ErrorCode> {
    auto cullingShader = Vk::CreateShaderDesc<Shaders::Modules::CullingCS>();
    if (!culling.cullingLayout.Build(ctx.Device(), cullingShader, VK_SHADER_STAGE_COMPUTE_BIT)) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }

    auto clusterCullingShader = Vk::CreateShaderDesc<Shaders::Modules::ClusterCullingCS>();
    auto clusterDispatch      = Vk::ReflectComputeDispatchSize(clusterCullingShader);
    if (!clusterDispatch) {
        return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
    }
    const size_t numClusters = static_cast<size_t>((*clusterDispatch)[0]) * (*clusterDispatch)[1] * (*clusterDispatch)[2];

    if (auto built = Vk::BuildHeapPassBindings(
            heapManager, culling.cullingLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame, culling.cullingHeapBindings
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
            return CreatePerFrame<InstanceData>(allocator, kGpuCullingMaxInstances, kInstanceUsage, Vk::MemoryUsage::CPUToGPU)
                .and_then([&](auto&& idb) {
                    frames.instanceDataBuffers = std::forward<decltype(idb)>(idb);
                    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
                        Vk::Debug::SetBufferName(ctx, frames.instanceDataBuffers[i].Handle(), std::format("InstanceData.Frame{}", i));
                    }
                    return CreatePerFrame<VkDrawIndirectCommand>(allocator, kGpuCullingMaxInstances, kIndirectUsage, Vk::MemoryUsage::GPUOnly);
                })
                .and_then([&](auto&& icb1) {
                    frames.indirectCommandsBuffers = std::forward<decltype(icb1)>(icb1);
                    return CreatePerFrame<VkDrawIndirectCommand>(allocator, kGpuCullingMaxInstances, kIndirectUsage, Vk::MemoryUsage::GPUOnly);
                })
                .and_then([&](auto&& icb2) {
                    frames.indirectCommandsBuffersPass2 = std::forward<decltype(icb2)>(icb2);
                    return CreatePerFrame<uint32_t>(allocator, kGpuCullingMaxInstances, kCandidateUsage, Vk::MemoryUsage::GPUOnly);
                })
                .and_then([&](auto&& spcb) {
                    frames.secondPassCandidatesBuffers = std::forward<decltype(spcb)>(spcb);
                    return CreatePerFrame<uint32_t>(allocator, 1, kCountUsage, Vk::MemoryUsage::GPUOnly);
                })
                .transform([&](auto&& spcnt) { frames.secondPassCountBuffers = std::forward<decltype(spcnt)>(spcnt); });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            Vk::HeapMappingArena mappingArena {heapManager};
            return culling.cullingPass.BuildHeap(
                ctx.Device(), cullingShader, mappingArena.Map(culling.cullingHeapBindings.mappings), culling.cullingHeapBindings.indexPushOffset,
                &pipelineBinaries
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            // Bounds, grid and counter are written by compute and read by graphics,
            // so they are shared across every family the device exposes. Which
            // families those are is the allocator's business now: it deduplicated
            // them when it was bound to the device.
            auto bounds = Vk::TypedBuffer<ClusterBounds>::Create(
                allocator, numClusters, Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress,
                Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue
            );
            if (!bounds) {
                return std::unexpected(bounds.error());
            }
            clusterBoundsBuffer = std::move(*bounds);

            if (!culling.clusterCullingDescLayout.Build(ctx.Device(), clusterCullingShader, VK_SHADER_STAGE_COMPUTE_BIT)) {
                return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
            }
            if (auto built = Vk::BuildHeapPassBindings(
                    heapManager, culling.clusterCullingDescLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame,
                    culling.clusterCullingHeapBindings
                );
                !built) {
                return std::unexpected(built.error());
            }

            constexpr Vk::BufferUsage kClusterGridUsage   = Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress;
            constexpr Vk::BufferUsage kLightIndexUsage    = Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress;
            constexpr Vk::BufferUsage kGlobalCounterUsage = Vk::BufferUsage::Storage | Vk::BufferUsage::TransferDst | Vk::BufferUsage::ShaderDeviceAddress;

            return CreatePerFrame<ClusterVolume>(allocator, numClusters, kClusterGridUsage, Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue)
                .and_then([&](auto&& cgb) {
                    frames.clusterGridBuffers = std::forward<decltype(cgb)>(cgb);
                    return CreatePerFrame<uint32_t>(allocator, numClusters * 64, kLightIndexUsage, Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue);
                })
                .and_then([&](auto&& lsb) {
                    frames.lightIndexListBuffers = std::forward<decltype(lsb)>(lsb);
                    return CreatePerFrame<uint32_t>(allocator, 1, kGlobalCounterUsage, Vk::MemoryUsage::GPUOnly, Vk::QueueSharing::AnyQueue);
                })
                .and_then([&](auto&& gcb) -> std::expected<void, ErrorCode> {
                    frames.globalCounterBuffers = std::forward<decltype(gcb)>(gcb);
                    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
                        if (auto immediate = Vk::ExecuteImmediate(
                                graphicsCmdRing,
                                [&](VkCommandBuffer cmd) -> void {
                                    Vk::FillBuffer(cmd, frames.clusterGridBuffers[i], 0, 0u);
                                    Vk::FillBuffer(cmd, frames.globalCounterBuffers[i], 0, 0u);
                                    Vk::BufferBarrier::Record(
                                        cmd,
                                        std::to_array({
                                            frames.clusterGridBuffers[i].BarrierForComputeReadWrite(),
                                            frames.globalCounterBuffers[i].BarrierForComputeReadWrite(),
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
            if (!culling.clusterBoundsDescLayout.Build(ctx.Device(), bDesc, VK_SHADER_STAGE_COMPUTE_BIT)) {
                return std::unexpected(Vk::PipelineBuilderError::PipelineCreationFailed);
            }
            if (auto built = Vk::BuildHeapPassBindings(
                    heapManager, culling.clusterBoundsDescLayout.sets[0], 0, GPUABI::kScenePushLayout.heapIndexOffset, Vk::HeapLifecycle::Frame,
                    culling.clusterBoundsHeapBindings
                );
                !built) {
                return std::unexpected(built.error());
            }
            Vk::HeapMappingArena mappingArena {heapManager};
            return culling.clusterBoundsPass.BuildHeap(
                ctx.Device(), bDesc, mappingArena.Map(culling.clusterBoundsHeapBindings.mappings), culling.clusterBoundsHeapBindings.indexPushOffset,
                &pipelineBinaries
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            Vk::HeapMappingArena mappingArena {heapManager};
            return culling.clusterCullingPass.BuildHeap(
                ctx.Device(), clusterCullingShader, mappingArena.Map(culling.clusterCullingHeapBindings.mappings),
                culling.clusterCullingHeapBindings.indexPushOffset, &pipelineBinaries
            );
        })
        .and_then([&]() -> std::expected<void, ErrorCode> {
            if (!ctx.RayTracingSupported()) {
                return {};
            }
            const Vk::AccelerationStructureSizes tlasSizes = Vk::GetTLASSizes(ctx.Device(), kGpuCullingMaxInstances);

            return CreatePerFrame(
                       allocator, tlasSizes.acceleration_structure_size, Vk::BufferUsage::AccelerationStructureStorage | Vk::BufferUsage::ShaderDeviceAddress,
                       Vk::MemoryUsage::GPUOnly
            )
                .and_then([&](auto&& tb) {
                    frames.tlasBuffer = std::forward<decltype(tb)>(tb);
                    return CreatePerFrame(
                        allocator, tlasSizes.build_scratch_size, Vk::BufferUsage::Storage | Vk::BufferUsage::ShaderDeviceAddress, Vk::MemoryUsage::GPUOnly,
                        ctx.AccelerationStructureScratchAlignment()
                    );
                })
                .and_then([&](auto&& tsb) {
                    frames.tlasScratchBuffer = std::forward<decltype(tsb)>(tsb);
                    return CreatePerFrame<VkAccelerationStructureInstanceKHR>(
                        allocator, kGpuCullingMaxInstances, Vk::BufferUsage::ShaderDeviceAddress | Vk::BufferUsage::AccelerationStructureBuildInput,
                        Vk::MemoryUsage::CPUToGPU
                    );
                })
                .and_then([&](auto&& tib) -> std::expected<void, ErrorCode> {
                    frames.tlasInstanceBuffers = std::forward<decltype(tib)>(tib);
                    for (uint32_t i = 0; i < Vk::kFramesInFlight; ++i) {
                        auto tlas = Vk::CreateAccelerationStructure(
                            ctx.Device(), frames.tlasBuffer[i].Handle(), tlasSizes.acceleration_structure_size, Vk::AccelerationStructureType::TopLevel
                        );
                        if (!tlas) {
                            return std::unexpected(tlas.error());
                        }
                        frames.tlas[i] = std::move(*tlas);
                        if (!frames.tlas[i].Valid()) {
                            return std::unexpected(Vk::RaytracingError::AccelerationStructureCreationFailed);
                        }
                        frames.tlasAddresses[i] = Vk::DeviceAddress<> {Vk::GetAccelerationStructureAddress(ctx.Device(), frames.tlas[i].Get())};
                    }
                    return {};
                });
        })
        .and_then([&]() -> std::expected<void, ErrorCode> { return BuildSkinningPipeline(); });
}

} // namespace ZHLN::Renderer
